// The client and server state machines against each other in memory: every negotiable
// combination of suite, group and signature scheme; HelloRetryRequest; SNI and ALPN;
// tickets and resumption; KeyUpdate both ways; close_notify; and each refusal a peer's
// misbehaviour must meet, with the alert RFC 8446 names for it.
#include "harness.hpp"
#include <cstring>
#include <string>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/server.hpp>

using namespace vtr;
using namespace vtr::tls;
using namespace vtr::tls::testing;

namespace {

using p256_signer = crypto::ecdsa_p256_sha256::signer;
using p384_signer = crypto::ecdsa_p384_sha384::signer;
using ed_signer = crypto::ed25519::signer;

p256_signer p256_key() {
  return *p256_signer::from_private(std::span<const std::byte, 32>(cert("key_p256").data(), 32));
}
p384_signer p384_key() {
  return *p384_signer::from_private(std::span<const std::byte, 48>(cert("key_p384").data(), 48));
}
ed_signer ed_key() {
  return ed_signer::from_seed(std::span<const std::byte, 32>(cert("key_ed25519").data(), 32));
}

template <class Signer>
Signer make_key();
template <>
p256_signer make_key<p256_signer>() {
  return p256_key();
}
template <>
p384_signer make_key<p384_signer>() {
  return p384_key();
}
template <>
ed_signer make_key<ed_signer>() {
  return ed_key();
}

// A client and a server of providers CP and SP, the server signing with Signer.
template <class CP = default_provider, class SP = default_provider, class Signer = p256_signer>
struct duo {
  fixed_clock clock;
  seeded_drbg crng{1}, srng{2};
  anchors trust{"root_p256", "root_rsa"};
  x509_authenticator<typename CP::schemes> auth{trust.list};
  Signer key = make_key<Signer>();
  std::vector<std::span<const std::byte>> chain{cert("leaf_p256")};
  ticket_keys<> tickets;
  std::vector<std::string_view> client_alpn, server_alpn, names;
  bytes cstore = bytes(16384), sstore = bytes(4096);
  client_config<CP, x509_authenticator<typename CP::schemes>> ccfg{
      .random = crng.drbg, .clock = clock_ref(clock), .authenticator = auth,
      .server_name = "server.test"};
  server_config<SP, Signer> scfg{
      .random = srng.drbg, .clock = clock_ref(clock), .certificates = {}, .key = key};
  std::optional<client<CP>> c;
  std::optional<server<SP, Signer>> s;
  side cs, ss;

  duo() { REQUIRE(tickets.rotate(srng)); }

  void make() {
    scfg.certificates = chain;
    scfg.alpn = server_alpn;
    scfg.server_names = names;
    ccfg.alpn = client_alpn;
    c.emplace(ccfg, cstore);
    s.emplace(scfg, sstore);
    cs = side{};
    ss = side{};
  }
  bool start() {
    bytes out(out_size);
    auto n = c->start(out);
    if (!n)
      return false;
    ss.inbox.assign(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(*n));
    return true;
  }
  template <class T>
  void run(T&& tamper) {
    make();
    REQUIRE(start());
    pump(*c, cs, *s, ss, tamper);
  }
  void run() {
    run([](bool, bytes&) {});
  }
  bool connected() const { return c->connected() && s->connected(); }

  // Sends `n` bytes each way and checks they arrive whole.
  bool exchange(std::size_t n) {
    bytes msg(n), out(out_size * 4);
    for (std::size_t i = 0; i < n; ++i)
      msg[i] = static_cast<std::byte>(i * 7 + 1);
    const std::size_t c_before = cs.app.size(), s_before = ss.app.size();
    for (std::size_t off = 0; off < n;) {
      auto w = c->write(std::span(msg).subspan(off), out);
      if (!w || w->consumed == 0)
        return false;
      ss.inbox.insert(ss.inbox.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(w->written));
      off += w->consumed;
    }
    for (std::size_t off = 0; off < n;) {
      auto w = s->write(std::span(msg).subspan(off), out);
      if (!w || w->consumed == 0)
        return false;
      cs.inbox.insert(cs.inbox.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(w->written));
      off += w->consumed;
    }
    pump(*c, cs, *s, ss);
    return ss.app.size() - s_before == n && cs.app.size() - c_before == n &&
           std::memcmp(ss.app.data() + s_before, msg.data(), n) == 0 &&
           std::memcmp(cs.app.data() + c_before, msg.data(), n) == 0;
  }
};

} // namespace

TEST_CASE("connection: a full handshake, data both ways, close_notify both ways") {
  duo<> d;
  d.run();
  REQUIRE(d.connected());
  CHECK(d.cs.saw(event::handshake_done));
  CHECK(d.ss.saw(event::handshake_done));
  CHECK_EQ(d.c->cipher_suite(), aes_128_gcm_sha256::code);
  CHECK_EQ(d.c->key_share_group(), group_code::x25519);
  CHECK_EQ(d.c->signature_scheme(), scheme_code::ecdsa_secp256r1_sha256);
  CHECK(!d.c->resumed());
  CHECK(!d.c->hello_retried());
  CHECK(d.exchange(1));
  CHECK(d.exchange(40000));
  bytes out(out_size);
  auto n = d.c->close(out);
  REQUIRE(n.has_value());
  d.ss.inbox.insert(d.ss.inbox.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(*n));
  pump(*d.c, d.cs, *d.s, d.ss);
  CHECK(d.ss.saw(event::peer_closed));
  CHECK(d.s->read_closed());
  // Half-close: the server still sends after the client's close_notify.
  auto w = d.s->write(as_bytes("after"), out);
  REQUIRE(w.has_value());
  d.cs.inbox.insert(d.cs.inbox.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(w->written));
  pump(*d.c, d.cs, *d.s, d.ss);
  CHECK_EQ(std::string(reinterpret_cast<const char*>(d.cs.app.data()) + d.cs.app.size() - 5, 5),
           "after");
  CHECK(!d.c->write(as_bytes("x"), out).has_value()); // the client closed its side
}

// --- Negotiation: every suite, group and scheme -----------------------------------------

namespace {

template <class Suite, class Group>
using forced = provider<suite_list<Suite>, group_list<Group>, default_schemes>;

// The default client against a server that offers only Suite and Group: the client's
// first share is X25519, so any other group goes through a HelloRetryRequest.
template <class Suite, class Group>
void check_negotiates() {
  duo<default_provider, forced<Suite, Group>> d;
  d.run();
  REQUIRE(d.connected());
  CHECK_EQ(d.c->cipher_suite(), Suite::code);
  CHECK_EQ(d.s->cipher_suite(), Suite::code);
  CHECK_EQ(d.c->key_share_group(), Group::code);
  CHECK_EQ(d.s->key_share_group(), Group::code);
  CHECK_EQ(d.c->hello_retried(), Group::code != group_code::x25519);
  CHECK_EQ(d.s->hello_retried(), Group::code != group_code::x25519);
  CHECK(d.exchange(20000));
}

template <class Suite>
void check_suite() {
  check_negotiates<Suite, x25519>();
  check_negotiates<Suite, secp256r1>();
  check_negotiates<Suite, secp384r1>();
}

} // namespace

TEST_CASE("connection: AES-128-GCM with each group") { check_suite<aes_128_gcm_sha256>(); }
TEST_CASE("connection: AES-256-GCM with each group") { check_suite<aes_256_gcm_sha384>(); }
TEST_CASE("connection: ChaCha20-Poly1305 with each group") {
  check_suite<chacha20_poly1305_sha256>();
}

TEST_CASE("connection: a client whose first share is P-256 or P-384 needs no retry") {
  {
    using cp = provider<default_suites, group_list<secp256r1, x25519>, default_schemes>;
    duo<cp> d;
    d.run();
    REQUIRE(d.connected());
    CHECK_EQ(d.c->key_share_group(), group_code::secp256r1);
    CHECK(!d.c->hello_retried());
  }
  {
    using cp = provider<default_suites, group_list<secp384r1>, default_schemes>;
    duo<cp> d;
    d.run();
    REQUIRE(d.connected());
    CHECK_EQ(d.c->key_share_group(), group_code::secp384r1);
    CHECK(!d.c->hello_retried());
  }
}

TEST_CASE("connection: the server's suite preference wins") {
  using cp = provider<suite_list<chacha20_poly1305_sha256, aes_256_gcm_sha384>, default_groups,
                      default_schemes>;
  using sp = provider<suite_list<aes_256_gcm_sha384, chacha20_poly1305_sha256>, default_groups,
                      default_schemes>;
  duo<cp, sp> d;
  d.run();
  REQUIRE(d.connected());
  CHECK_EQ(d.c->cipher_suite(), aes_256_gcm_sha384::code);
}

TEST_CASE("connection: ECDSA P-384 with an intermediate, and Ed25519") {
  {
    duo<default_provider, default_provider, p384_signer> d;
    d.chain = {cert("leaf_p384"), cert("ica_p384")};
    d.run();
    REQUIRE(d.connected());
    CHECK_EQ(d.c->signature_scheme(), scheme_code::ecdsa_secp384r1_sha384);
    CHECK(d.exchange(100));
  }
  {
    duo<default_provider, default_provider, ed_signer> d;
    d.chain = {cert("leaf_ed25519")};
    d.run();
    REQUIRE(d.connected());
    CHECK_EQ(d.c->signature_scheme(), scheme_code::ed25519);
    CHECK(d.exchange(100));
  }
}

TEST_CASE("connection: a chain signed with RSA verifies through the provider's RSA schemes") {
  duo<> d;
  d.chain = {cert("leaf_rsa_signed")};
  d.run();
  CHECK(d.connected());
}
