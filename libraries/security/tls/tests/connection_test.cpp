// The client and server state machines against each other in memory: every negotiable
// combination of suite, group and signature scheme; HelloRetryRequest; SNI and ALPN;
// tickets and resumption; KeyUpdate both ways; close_notify; and each refusal a peer's
// misbehaviour must meet, with the alert RFC 8446 names for it. Built twice: as
// tls_connection_option_test (VTR_TLS_QUIC_OPTION) every server's provider is wrapped in
// with_quic_option, and none is given set_quic(), so the suite shows a server that can do
// both transports is the stream server on a stream (decision 0217).
#include "harness.hpp"
#include "rogue.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <vtr/crypto/x25519.hpp>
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

// The provider a server of this build runs over.
#if VTR_TLS_QUIC_OPTION
template <class P>
using server_side = with_quic_option<P>;
#else
template <class P>
using server_side = P;
#endif

// A client and a server of providers CP and SP (server_side<SP>), the server signing with
// Signer.
template <class CP = default_provider, class SP0 = default_provider, class Signer = p256_signer>
struct duo {
  using SP = server_side<SP0>;
  fixed_clock clock;
  seeded_drbg crng{1}, srng{2};
  anchors trust{"root_p256", "root_rsa"};
  x509_authenticator<typename CP::schemes> auth{trust.list};
  Signer key = make_key<Signer>();
  std::vector<std::span<const std::byte>> chain{cert("leaf_p256")};
  ticket_keys<> tickets;
  std::vector<std::string_view> client_alpn, server_alpn, names;
  bytes cstore = bytes(16384), sstore = bytes(4096);
  client_config<CP, x509_authenticator<typename CP::schemes>> ccfg{.random = crng.drbg,
                                                                   .clock = clock_ref(clock),
                                                                   .authenticator = auth,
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
    if (!scfg.tickets)
      scfg.tickets = ticket_ref(tickets);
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
      ss.inbox.insert(ss.inbox.end(), out.begin(),
                      out.begin() + static_cast<std::ptrdiff_t>(w->written));
      off += w->consumed;
    }
    for (std::size_t off = 0; off < n;) {
      auto w = s->write(std::span(msg).subspan(off), out);
      if (!w || w->consumed == 0)
        return false;
      cs.inbox.insert(cs.inbox.end(), out.begin(),
                      out.begin() + static_cast<std::ptrdiff_t>(w->written));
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
  d.cs.inbox.insert(d.cs.inbox.end(), out.begin(),
                    out.begin() + static_cast<std::ptrdiff_t>(w->written));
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

// --- SNI and ALPN ---------------------------------------------------------------------------

TEST_CASE("connection: an ALPN name that cannot be sent (empty, over 255 bytes) fails start") {
  // RFC 7301 3.1: empty names are not sent and names are not truncated.
  const std::string long_name(256, 'x');
  for (const std::string_view bad : {std::string_view{}, std::string_view(long_name)}) {
    duo<> d;
    d.client_alpn = {"h2", bad};
    d.make();
    CHECK(!d.start());
  }
  duo<> d;
  d.client_alpn = {"h2", std::string_view(long_name).substr(0, 255)};
  d.make();
  CHECK(d.start());
}

TEST_CASE("connection: ALPN agrees on the server's preference; none in common fails both") {
  {
    duo<> d;
    d.client_alpn = {"h2", "http/1.1"};
    d.server_alpn = {"http/1.1", "h2"};
    d.run();
    REQUIRE(d.connected());
    CHECK_EQ(std::string(d.c->alpn()), "http/1.1");
    CHECK_EQ(std::string(d.s->alpn()), "http/1.1");
  }
  { // the client offers none: the server selects none
    duo<> d;
    d.server_alpn = {"h2"};
    d.run();
    REQUIRE(d.connected());
    CHECK(d.c->alpn().empty());
    CHECK(d.s->alpn().empty());
  }
  {
    duo<> d;
    d.client_alpn = {"h2"};
    d.server_alpn = {"http/1.1"};
    d.run();
    CHECK(d.ss.failed);
    CHECK(d.ss.error == alert::no_application_protocol);
    CHECK(d.cs.failed);
    CHECK(d.cs.from_peer);
    CHECK(d.cs.error == alert::no_application_protocol);
  }
}

TEST_CASE("connection: SNI: the server's names, a wildcard certificate, an IP literal") {
  {
    duo<> d;
    d.names = {"server.test"};
    d.run();
    REQUIRE(d.connected());
    CHECK_EQ(std::string(d.s->server_name()), "server.test");
  }
  {
    duo<> d;
    d.names = {"elsewhere.test"};
    d.run();
    CHECK(d.cs.failed);
    CHECK(d.cs.from_peer);
    CHECK(d.cs.error == alert::unrecognized_name);
  }
  {
    duo<> d;
    d.ccfg.server_name = "a.wild.test";
    d.run();
    CHECK(d.connected());
  }
  { // an IP literal is not sent (RFC 6066 3) and matches the certificate's IP address
    duo<> d;
    d.ccfg.server_name = "127.0.0.1";
    d.run();
    REQUIRE(d.connected());
    CHECK(d.s->server_name().empty());
  }
  { // the certificate does not name the host
    duo<> d;
    d.ccfg.server_name = "other.test";
    d.run();
    CHECK(d.cs.failed);
    CHECK(!d.cs.from_peer);
    CHECK(d.cs.error == alert::bad_certificate);
  }
}

// --- Tickets and resumption ----------------------------------------------------------------

namespace {

// A session kept from a client's last ticket, with its own copy of the ticket's bytes.
struct kept {
  session s;
  bytes ticket;
  // The session and the bytes event::ticket delivered (side::last_ticket).
  void keep(const session& from, const bytes& ticket_bytes) {
    s = from.clone();
    ticket = ticket_bytes;
    s.ticket = ticket;
  }
};

// A full handshake that leaves a ticket in `k`.
template <class D>
void first_connection(D& d, kept& k) {
  d.run();
  REQUIRE(d.connected());
  REQUIRE(d.cs.saw(event::ticket));
  // The client's session holds no view of the record; it is usable once given the copy.
  CHECK(d.c->ticket().ticket.empty());
  CHECK(!d.c->ticket().usable(d.clock.ms));
  k.keep(d.c->ticket(), d.cs.last_ticket);
  CHECK(k.s.usable(d.clock.ms));
}

} // namespace

TEST_CASE("connection: a ticket resumes the session (psk_dhe_ke), skipping the certificate") {
  duo<> d;
  kept k;
  first_connection(d, k);
  CHECK_EQ(d.s->server_counters().tickets_sent, 1u);
  CHECK_EQ(k.s.lifetime, 7200u);
  CHECK_EQ(k.s.psk_size, 32u);
  d.clock.ms += 5000;
  d.ccfg.resume = &k.s;
  d.chain = {}; // a resumed handshake sends no certificate: none is needed
  d.run();
  REQUIRE(d.connected());
  CHECK(d.c->resumed());
  CHECK(d.s->resumed());
  CHECK_EQ(d.s->server_counters().psk_accepted, 1u);
  CHECK_EQ(d.c->signature_scheme(), 0u);
  CHECK(d.exchange(1000));
  // The resumed connection issues a fresh ticket, which resumes too.
  REQUIRE(d.cs.saw(event::ticket));
  kept k2;
  k2.keep(d.c->ticket(), d.cs.last_ticket);
  CHECK(to_hex(k2.ticket) != to_hex(k.ticket));
  d.ccfg.resume = &k2.s;
  d.run();
  REQUIRE(d.connected());
  CHECK(d.c->resumed());
}

TEST_CASE("connection: several tickets per handshake, each different") {
  duo<> d;
  d.scfg.tickets_per_handshake = 3;
  d.run();
  REQUIRE(d.connected());
  std::size_t n = 0;
  for (const auto& e : d.cs.events)
    n += e.what == event::ticket;
  CHECK_EQ(n, 3u);
  CHECK_EQ(d.s->server_counters().tickets_sent, 3u);
  CHECK_EQ(d.tickets.stats().sealed, 3u);
  // Each ticket: its own AEAD nonce (its first 12 bytes) and its own PSK (its own ticket
  // nonce in the NewSessionTicket, 4.6.1).
  REQUIRE(d.cs.tickets.size() == 3);
  std::vector<std::string> nonces, psks;
  std::vector<std::uint32_t> age_adds;
  for (const bytes& t : d.cs.tickets) {
    nonces.push_back(to_hex(std::span(t).first(12)));
    std::byte plain[max_ticket_state];
    const std::size_t pn = d.tickets.open(t, plain);
    auto st = decode_ticket_state(std::span(plain, pn));
    REQUIRE(st.has_value());
    psks.push_back(to_hex(st->psk.view().first(st->psk_size)));
    age_adds.push_back(st->age_add);
  }
  for (std::size_t i = 0; i < 3; ++i)
    for (std::size_t j = i + 1; j < 3; ++j) {
      CHECK(nonces[i] != nonces[j]);
      CHECK(psks[i] != psks[j]);
      CHECK(age_adds[i] != age_adds[j]); // a fresh ticket_age_add each (4.6.1)
    }
}

TEST_CASE("connection: a ticket lifetime over 7 days is sent as 7 days (4.6.1)") {
  duo<> d;
  d.scfg.ticket_lifetime = 700000;
  d.run();
  REQUIRE(d.connected());
  REQUIRE(d.cs.saw(event::ticket));
  CHECK_EQ(d.c->ticket().lifetime, 604800u);
}

namespace {

// A ClientHello by hand that offers `count` PSK identities, the one at `valid` being the
// session's ticket with its binder (the others are junk), and the given PSK modes.
bytes resumption_hello(const kept& k, std::span<const std::byte> share, bytes modes,
                       std::size_t count, std::size_t valid) {
  hello_spec h;
  h.share_list = {{group_code::x25519, share}};
  h.sni = "server.test"; // the name the session is bound to
  h.extra.push_back(ext_bytes([&](writer& w) { write_psk_key_exchange_modes(w, modes); }));
  std::vector<bytes> junk(count, bytes(40, std::byte{0x77}));
  std::vector<psk_identity> ids;
  for (std::size_t i = 0; i < count; ++i)
    ids.push_back(
        {i == valid ? std::span<const std::byte>(k.ticket) : std::span<const std::byte>(junk[i]),
         0});
  const bytes zero(32);
  std::vector<std::span<const std::byte>> binders(count, std::span<const std::byte>(zero));
  h.extra.push_back(ext_bytes([&](writer& w) { write_pre_shared_key_client(w, ids, binders); }));
  bytes m = client_hello_message(h);
  using H = crypto::sha256;
  const std::size_t wire = 2 + count * 33;
  transcript<H> t;
  t.update(std::span(m).first(m.size() - wire));
  const early_secret<H> early(k.s.psk.view().first(32));
  const auto key = finished_key<H>(early.binder_key(psk_kind::resumption).view());
  const auto b = verify_data<H>(key.view(), t.current());
  std::memcpy(m.data() + m.size() - wire + 2 + valid * 33 + 1, b.data(), 32);
  return m;
}

} // namespace

TEST_CASE("connection: the server resumes only with psk_dhe_ke, within its identity bound") {
  duo<> d;
  kept k;
  first_connection(d, k);
  rogue r(true);
  struct row {
    bytes modes;
    std::size_t count, valid;
    bool resumes;
  };
  for (const row& w : {row{{std::byte{1}}, 1, 0, true},               // the control
                       row{{std::byte{0}}, 1, 0, false},              // psk_ke only: no
                       row{{std::byte{0}, std::byte{1}}, 1, 0, true}, // both
                       row{{std::byte{1}}, 4, 3, true},               // the fourth identity
                       row{{std::byte{1}}, 5, 4, false}}) {           // past max_psk_identities
    d.make();
    const bytes out =
        deliver(*d.s, d.ss,
                rogue::plain(content_type::handshake,
                             resumption_hello(k, r.pub(), w.modes, w.count, w.valid)));
    CHECK(!d.ss.failed);
    CHECK_EQ(d.s->resumed(), w.resumes);
    if (w.resumes) {
      // The ServerHello (the first record) names the identity chosen.
      auto f = frame_record(out);
      REQUIRE(f.has_value());
      rogue reader(true);
      const auto msgs =
          reader.read(bytes(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(f->size)));
      REQUIRE(msgs.size() == 1);
      server_hello sh;
      REQUIRE(parse_server_hello(std::span(msgs[0]).subspan(4), sh).has_value());
      const extension* pk = sh.extensions.find(ext::pre_shared_key);
      REQUIRE(pk != nullptr);
      CHECK_EQ(*parse_pre_shared_key_server(pk->data), w.valid);
    }
  }
}

TEST_CASE("connection: a tampered ticket falls back to a full handshake") {
  duo<> d;
  kept k;
  first_connection(d, k);
  k.ticket[k.ticket.size() / 2] ^= std::byte{1};
  d.ccfg.resume = &k.s;
  d.run();
  REQUIRE(d.connected());
  CHECK(!d.c->resumed());
  CHECK_EQ(d.s->server_counters().psk_refused, 1u);
  CHECK_EQ(d.tickets.stats().refused, 1u);
}

TEST_CASE("connection: a ticket with the PSK changed fails the binder: decrypt_error") {
  duo<> d;
  kept k;
  first_connection(d, k);
  bytes psk(k.s.psk.view().begin(), k.s.psk.view().end());
  psk[0] ^= std::byte{1};
  std::memcpy(k.s.psk.data().data(), psk.data(), psk.size());
  d.ccfg.resume = &k.s;
  d.run();
  CHECK(d.ss.failed);
  CHECK(d.ss.error == alert::decrypt_error);
  CHECK(d.cs.failed);
  CHECK(d.cs.from_peer);
}

TEST_CASE("connection: a replayed resumption ClientHello gets an answer no one can finish") {
  duo<> d;
  kept k;
  first_connection(d, k);
  d.ccfg.resume = &k.s;
  d.make();
  REQUIRE(d.start());
  const bytes hello = d.ss.inbox;
  pump(*d.c, d.cs, *d.s, d.ss);
  REQUIRE(d.connected());
  // The attacker replays the hello to a fresh server: it is accepted (1-RTT PSK has no
  // anti-replay, RFC 8446 8 is about 0-RTT), but its keys come from a new server random
  // and key share, so the original client's Finished does not open.
  server<duo<>::SP, p256_signer> replayed(d.scfg, d.sstore);
  side rs;
  bytes answer = deliver(replayed, rs, hello);
  CHECK(!rs.failed);
  CHECK(replayed.resumed());
  // The client's Finished from the real exchange: the last record the client sent.
  duo<> e;
  kept k2;
  first_connection(e, k2);
  e.ccfg.resume = &k2.s;
  e.make();
  REQUIRE(e.start());
  const bytes hello2 = e.ss.inbox;
  bytes flight;
  feed(*e.s, e.ss, flight);
  e.cs.inbox = flight;
  bytes client_finished;
  feed(*e.c, e.cs, client_finished);
  REQUIRE(e.c->connected());
  server<duo<>::SP, p256_signer> replayed2(e.scfg, e.sstore);
  side r2;
  (void)deliver(replayed2, r2, hello2);
  REQUIRE(!r2.failed);
  (void)deliver(replayed2, r2, client_finished);
  CHECK(r2.failed);
  CHECK(r2.error == alert::bad_record_mac);
  (void)answer;
}

TEST_CASE("connection: an expired ticket: the client does not offer it, the server refuses "
          "it") {
  duo<> d;
  d.scfg.ticket_lifetime = 10;
  kept k;
  first_connection(d, k);
  CHECK_EQ(k.s.lifetime, 10u);
  d.clock.ms += 11000;
  CHECK(!k.s.usable(d.clock.ms));
  d.ccfg.resume = &k.s;
  d.run();
  REQUIRE(d.connected());
  CHECK(!d.c->resumed());
  CHECK_EQ(d.s->server_counters().psk_refused, 0u); // not offered
  // A client that believes it is fresh: the server checks the age itself.
  k.s.lifetime = 100;
  d.run();
  REQUIRE(d.connected());
  CHECK(!d.c->resumed());
  CHECK_EQ(d.s->server_counters().psk_refused, 1u);
}

TEST_CASE("connection: key rotation keeps one previous key") {
  duo<> d;
  kept k;
  first_connection(d, k);
  REQUIRE(d.tickets.rotate(d.srng));
  d.ccfg.resume = &k.s;
  d.run();
  REQUIRE(d.connected());
  CHECK(d.c->resumed()); // the previous key still opens it
  REQUIRE(d.tickets.rotate(d.srng));
  d.run();
  REQUIRE(d.connected());
  CHECK(!d.c->resumed()); // two rotations: gone
  CHECK_EQ(d.tickets.stats().rotations, 3u);
}

TEST_CASE("connection: a session from another hash's suite is not resumed") {
  using sp = provider<suite_list<aes_256_gcm_sha384>, default_groups, default_schemes>;
  duo<default_provider, sp> d;
  kept k;
  first_connection(d, k);
  CHECK_EQ(k.s.suite, aes_256_gcm_sha384::code);
  using sp2 = provider<suite_list<aes_128_gcm_sha256>, default_groups, default_schemes>;
  duo<default_provider, sp2> e;
  e.ccfg.resume = &k.s;
  // Give e the same ticket key as d, so the identity opens: the suite's hash then refuses.
  e.scfg.tickets = ticket_ref(d.tickets);
  e.run();
  REQUIRE(e.connected());
  CHECK(!e.c->resumed());
  CHECK(e.s->server_counters().psk_refused >= 1u);
  // After a HelloRetryRequest to a suite of another hash, the client's second hello no
  // longer offers the ticket (4.1.4).
  using sp3 = provider<suite_list<aes_128_gcm_sha256>, group_list<secp256r1>, default_schemes>;
  duo<default_provider, sp3> f;
  f.ccfg.resume = &k.s;
  f.ccfg.middlebox_compat = false;
  f.scfg.tickets = ticket_ref(d.tickets);
  int to_server = 0;
  bool first_offers = false, second_offers = true;
  f.run([&](bool to_client, bytes& b) {
    if (to_client || ++to_server > 2)
      return;
    rogue reader(false);
    const auto msgs = reader.read(b);
    REQUIRE(!msgs.empty());
    client_hello ch;
    REQUIRE(parse_client_hello(std::span(msgs[0]).subspan(4), ch).has_value());
    (to_server == 1 ? first_offers : second_offers) =
        ch.extensions.find(ext::pre_shared_key) != nullptr;
  });
  REQUIRE(f.connected());
  CHECK(f.c->hello_retried());
  CHECK(first_offers);
  CHECK(!second_offers);
  CHECK(!f.c->resumed());
}

TEST_CASE("connection: the authenticator needs a host name unless told otherwise") {
  {
    duo<> d;
    d.ccfg.server_name = "";
    d.run();
    CHECK(d.cs.failed);
    CHECK(!d.cs.from_peer);
    CHECK(d.auth.last_error() == x509::error::bad_reference_identity);
  }
  {
    duo<> d;
    x509_authenticator<default_schemes> any_name(d.trust.list, {}, false);
    const client_config<default_provider, x509_authenticator<default_schemes>> cfg{
        .random = d.crng.drbg, .clock = clock_ref(d.clock), .authenticator = any_name};
    d.make();
    d.c.emplace(cfg, d.cstore);
    REQUIRE(d.start());
    pump(*d.c, d.cs, *d.s, d.ss);
    CHECK(d.connected());
  }
}

namespace {
// Whether the first ClientHello of a run offered a PSK (the tamper hook sees it).
struct psk_watch {
  int to_server = 0;
  bool offered = false;
  void operator()(bool to_client, bytes& b) {
    if (to_client || ++to_server != 1)
      return;
    rogue reader(false);
    const auto msgs = reader.read(b);
    REQUIRE(!msgs.empty());
    client_hello ch;
    REQUIRE(parse_client_hello(std::span(msgs[0]).subspan(4), ch).has_value());
    offered = ch.extensions.find(ext::pre_shared_key) != nullptr;
  }
};
// The exporter is there only when the provider selects it (pay-for-use).
template <class C>
concept can_export = requires(const C& c, std::span<std::byte> o) {
  c.export_keying_material(std::string_view{}, std::span<const std::byte>{}, o);
};
} // namespace

TEST_CASE("connection: a session is offered only to the server name it was issued under (4.6.1)") {
  duo<> d;
  kept k;
  first_connection(d, k);
  { // another name the same certificate is valid for: not offered
    d.ccfg.resume = &k.s;
    d.ccfg.server_name = "a.wild.test";
    psk_watch w;
    d.run(std::ref(w));
    REQUIRE(d.connected());
    CHECK(!w.offered);
    CHECK(!d.c->resumed());
  }
  { // the same name, in another case and with a trailing dot: offered and resumed
    d.ccfg.server_name = "SERVER.test.";
    psk_watch w;
    d.run(std::ref(w));
    REQUIRE(d.connected());
    CHECK(w.offered);
    CHECK(d.c->resumed());
  }
  { // a client that breaks the rule: the server refuses a ticket from another name
    session other = k.s.clone();
    const auto b = detail::session_binding<crypto::sha256>("a.wild.test", {});
    std::memcpy(other.name_binding.data(), b.data(), 32);
    d.ccfg.resume = &other;
    d.ccfg.server_name = "a.wild.test";
    psk_watch w;
    d.run(std::ref(w));
    REQUIRE(d.connected());
    CHECK(w.offered);
    CHECK(!d.s->resumed());
    CHECK_EQ(d.s->server_counters().psk_refused, 1u);
  }
}

TEST_CASE("connection: the server resumes a ticket only under the ALPN protocol it was issued "
          "for") {
  duo<> d;
  d.server_alpn = {"h2", "http/1.1"};
  d.client_alpn = {"h2"};
  kept k;
  first_connection(d, k);
  CHECK_EQ(std::string(d.s->alpn()), "h2");
  d.ccfg.resume = &k.s;
  d.client_alpn = {"http/1.1"};
  d.run();
  REQUIRE(d.connected());
  CHECK_EQ(std::string(d.s->alpn()), "http/1.1");
  CHECK(!d.s->resumed());
  CHECK_EQ(d.s->server_counters().psk_refused, 1u);
  d.client_alpn = {"h2"};
  d.run();
  REQUIRE(d.connected());
  CHECK(d.s->resumed());
}

TEST_CASE("connection: exporters (7.5) agree and depend on the label, context and length") {
  using xp = with_exporter<default_provider>;
  static_assert(!can_export<client<default_provider>>);
  static_assert(!can_export<server<default_provider, p256_signer>>);
  static_assert(can_export<client<xp>> && can_export<server<xp, p256_signer>>);
  {
    duo<xp, xp> e;
    e.make();
    std::byte a[32];
    CHECK(e.c->export_keying_material("EXPORTER-test", {}, a).error() == alert::internal_error);
    CHECK(e.s->export_keying_material("EXPORTER-test", {}, a).error() == alert::internal_error);
    // Mid-handshake: the server has chosen its suite and sent its flight, not connected.
    REQUIRE(e.start());
    bytes out(out_size);
    const auto st = e.s->receive(e.ss.inbox, out);
    REQUIRE((st.written != 0 && !e.s->connected()));
    CHECK(e.s->export_keying_material("EXPORTER-test", {}, a).error() == alert::internal_error);
  }
  duo<xp, xp> d;
  kept k;
  first_connection(d, k);
  const auto ctx = as_bytes("context");
  std::byte c1[32], s1[32], c2[32], c3[32], c4[20];
  REQUIRE(d.c->export_keying_material("EXPORTER-test", ctx, c1).has_value());
  REQUIRE(d.s->export_keying_material("EXPORTER-test", ctx, s1).has_value());
  CHECK_EQ(to_hex(c1), to_hex(s1));
  REQUIRE(d.c->export_keying_material("EXPORTER-other", ctx, c2).has_value());
  CHECK(to_hex(c1) != to_hex(c2));
  REQUIRE(d.c->export_keying_material("EXPORTER-test", {}, c3).has_value());
  CHECK(to_hex(c1) != to_hex(c3));
  REQUIRE(d.c->export_keying_material("EXPORTER-test", ctx, c4).has_value());
  CHECK(to_hex(std::span(c1).first(20)) != to_hex(c4)); // the length is in the label
  static std::byte big[255 * 32 + 1];
  CHECK(!d.c->export_keying_material("EXPORTER-test", {}, big).has_value());
  // A resumed connection has its own exporter secret.
  d.ccfg.resume = &k.s;
  d.run();
  REQUIRE(d.c->resumed());
  std::byte r1[32], r2[32];
  REQUIRE(d.c->export_keying_material("EXPORTER-test", ctx, r1).has_value());
  REQUIRE(d.s->export_keying_material("EXPORTER-test", ctx, r2).has_value());
  CHECK_EQ(to_hex(r1), to_hex(r2));
  CHECK(to_hex(r1) != to_hex(c1));
}

TEST_CASE("connection: without a ticket key, or with tickets not requested, no ticket is sent") {
  {
    duo<> d;
    d.tickets = ticket_keys<>(); // never rotated: no key
    d.run();
    REQUIRE(d.connected());
    CHECK(!d.cs.saw(event::ticket));
    CHECK_EQ(d.s->server_counters().tickets_not_sealed, 1u);
    CHECK_EQ(d.tickets.stats().exhausted, 1u);
  }
  {
    duo<> d;
    d.ccfg.request_tickets = false;
    d.run();
    REQUIRE(d.connected());
    CHECK(!d.cs.saw(event::ticket));
    CHECK_EQ(d.s->server_counters().tickets_sent, 0u);
  }
}

// --- KeyUpdate -------------------------------------------------------------------------------

TEST_CASE("connection: KeyUpdate each way; update_requested is answered") {
  duo<> d;
  d.run();
  REQUIRE(d.connected());
  bytes out(out_size);
  auto n = d.c->update_key(true, out);
  REQUIRE(n.has_value());
  d.ss.inbox.assign(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(*n));
  pump(*d.c, d.cs, *d.s, d.ss);
  CHECK_EQ(d.c->stats().key_updates_sent, 1u);
  CHECK_EQ(d.s->stats().key_updates_received, 1u);
  CHECK_EQ(d.s->stats().key_updates_sent, 1u); // the answer
  CHECK_EQ(d.c->stats().key_updates_received, 1u);
  CHECK(d.exchange(5000));
  n = d.s->update_key(false, out);
  REQUIRE(n.has_value());
  d.cs.inbox.assign(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(*n));
  pump(*d.c, d.cs, *d.s, d.ss);
  CHECK_EQ(d.c->stats().key_updates_received, 2u);
  CHECK_EQ(d.c->stats().key_updates_sent, 1u); // not requested: no answer
  CHECK(d.exchange(5000));
  // Neither side sends a KeyUpdate before its Finished (4.6.3).
  duo<> e;
  e.make();
  REQUIRE(e.start());
  CHECK(e.c->update_key(false, out).error() == alert::internal_error);
  CHECK(e.s->update_key(false, out).error() == alert::internal_error);
  CHECK_EQ(e.c->stats().key_updates_sent, 0u);
}

namespace {
// AES-128-GCM whose key is due for an update after 8 records.
struct short_lived_aes : aes_128_gcm_sha256 {
  static constexpr std::uint64_t max_records = 16;
};
} // namespace

TEST_CASE("connection: a KeyUpdate is sent by itself when key_update_due()") {
  using p = provider<suite_list<short_lived_aes>, default_groups, default_schemes>;
  duo<p, p> d;
  d.run();
  REQUIRE(d.connected());
  // Forty records each way, one write each: every 8 the sending key is due.
  for (int i = 0; i < 40; ++i)
    REQUIRE(d.exchange(10));
  CHECK(d.c->stats().key_updates_sent >= 4u);
  CHECK(d.s->stats().key_updates_sent >= 4u);
  CHECK_EQ(d.s->stats().key_updates_received, d.c->stats().key_updates_sent);
  CHECK(!d.cs.failed);
  CHECK(!d.ss.failed);
}

// --- Delivery and tampering ------------------------------------------------------------------

TEST_CASE("connection: records delivered a byte at a time") {
  duo<> d;
  d.make();
  REQUIRE(d.start());
  bytes to_server = d.ss.inbox, to_client;
  d.ss.inbox.clear();
  for (int round = 0; round < 8 && !d.connected(); ++round) {
    for (const std::byte b : to_server) {
      d.ss.inbox.push_back(b);
      feed(*d.s, d.ss, to_client);
    }
    to_server.clear();
    for (const std::byte b : to_client) {
      d.cs.inbox.push_back(b);
      feed(*d.c, d.cs, to_server);
    }
    to_client.clear();
  }
  CHECK(d.connected());
  CHECK(!d.cs.failed);
  CHECK(!d.ss.failed);
}

TEST_CASE("connection: it says while it holds a part of a handshake message, and keeps its storage "
          "then") {
  duo<> d;
  d.make();
  REQUIRE(d.start());
  constexpr std::size_t header = 5, half = 20;
  const bytes hello(d.ss.inbox.begin() + header, d.ss.inbox.end());
  const auto cut = hello.begin() + half;
  bytes other(4096);
  CHECK(!d.s->mid_message());
  CHECK(!d.s->keeps_messages()); // the storage has held nothing
  (void)deliver(*d.s, d.ss, rogue::plain(content_type::handshake, bytes(hello.begin(), cut)));
  CHECK(d.s->mid_message());
  CHECK(d.s->keeps_messages());
  CHECK(!d.s->move_messages(other));
  d.cs.inbox = deliver(*d.s, d.ss, rogue::plain(content_type::handshake, bytes(cut, hello.end())));
  CHECK(!d.s->mid_message());
  CHECK(d.s->keeps_messages());
  pump(*d.c, d.cs, *d.s, d.ss);
  CHECK(d.connected());
  CHECK(d.s->move_messages(other));
  CHECK(!d.s->keeps_messages());
}

TEST_CASE("connection: a bit flipped in a protected record is bad_record_mac") {
  for (const bool to_client : {true, false}) {
    duo<> d;
    int seen = 0;
    d.run([&](bool dir, bytes& b) {
      // The second delivery each way is protected (the first holds the hellos).
      if (dir == to_client && ++seen == 2 && b.size() > 20)
        b[b.size() - 5] ^= std::byte{0x10};
    });
    side& victim = to_client ? d.cs : d.ss;
    side& other = to_client ? d.ss : d.cs;
    CHECK(victim.failed);
    CHECK(!victim.from_peer);
    CHECK(victim.error == alert::bad_record_mac);
    CHECK(other.failed);
    CHECK(other.from_peer);
  }
}

// --- Resource exhaustion ----------------------------------------------------------------------

TEST_CASE("connection: an output buffer too small for the hello is internal_error") {
  duo<> d;
  d.make();
  bytes small(100);
  auto n = d.c->start(small);
  CHECK(!n.has_value());
  CHECK(n.error() == alert::internal_error);
}

TEST_CASE("connection: storage too small for a Certificate split across records") {
  // A message inside one record is read in place; storage holds only a message that
  // spans records. Forty certificates make a Certificate longer than a record.
  duo<> d;
  d.chain.assign(40, cert("leaf_p256"));
  d.cstore.resize(16384);
  d.run();
  CHECK(d.cs.failed);
  CHECK(!d.cs.from_peer);
  CHECK(d.cs.error == alert::illegal_parameter);
  CHECK(d.ss.failed);
  CHECK(d.ss.from_peer);
  CHECK(!d.connected());
  // With room for it, the message is reassembled; the chain is then too long for the
  // authenticator (eight certificates).
  duo<> e;
  e.chain.assign(40, cert("leaf_p256"));
  e.cstore.resize(32768);
  e.run();
  CHECK(e.cs.failed);
  CHECK(e.cs.error == alert::certificate_unknown);
}

TEST_CASE("connection: an output buffer too small for the server's flight fails cleanly") {
  duo<> d;
  d.make();
  REQUIRE(d.start());
  bytes small(400);
  auto st = d.s->receive(d.ss.inbox, small);
  CHECK(st.what == event::failed);
  CHECK(st.error == alert::internal_error);
  CHECK(d.s->failed());
}

TEST_CASE("connection: a write into a small buffer seals what fits, and resumes") {
  duo<> d;
  d.run();
  REQUIRE(d.connected());
  bytes msg(1000, std::byte{7}), out(300);
  std::size_t sent = 0;
  for (int i = 0; i < 10 && sent < msg.size(); ++i) {
    auto w = d.c->write(std::span(msg).subspan(sent), out);
    REQUIRE(w.has_value());
    CHECK(w->consumed > 0);
    sent += w->consumed;
    d.ss.inbox.insert(d.ss.inbox.end(), out.begin(),
                      out.begin() + static_cast<std::ptrdiff_t>(w->written));
  }
  CHECK_EQ(sent, msg.size());
  pump(*d.c, d.cs, *d.s, d.ss);
  CHECK_EQ(d.ss.app.size(), msg.size());
  bytes tiny(10);
  auto w = d.c->write(msg, tiny);
  REQUIRE(w.has_value());
  CHECK_EQ(w->consumed, 0u); // nothing fits: the caller must drain first
}

namespace {
struct failing_random {
  int allow = 0; // generate calls to grant before failing
  bool generate(std::span<std::byte> out) {
    if (allow-- <= 0)
      return false;
    for (auto& b : out)
      b = std::byte{0x42};
    return true;
  }
};
// A signer whose generator has failed.
struct refusing_signer {
  static constexpr std::uint16_t tls_scheme = scheme_code::ecdsa_secp256r1_sha256;
  std::expected<bytes, crypto::error> sign(failing_random& r, std::span<const std::byte>) const {
    std::byte b[1];
    if (!r.generate(b))
      return std::unexpected(crypto::error::entropy_failure);
    return std::unexpected(crypto::error::entropy_failure);
  }
};
} // namespace

TEST_CASE("connection: a generator that fails is internal_error on either side") {
  using fp = provider<default_suites, default_groups, default_schemes, failing_random>;
  fixed_clock clock;
  anchors trust{"root_p256"};
  x509_authenticator<default_schemes> auth{trust.list};
  for (int allow = 0; allow < 3; ++allow) {
    failing_random r{allow};
    client_config<fp, x509_authenticator<default_schemes>> cfg{.random = r,
                                                               .clock = clock_ref(clock),
                                                               .authenticator = auth,
                                                               .server_name = "server.test"};
    bytes store(16384), out(out_size);
    client<fp> c(cfg, store);
    auto n = c.start(out);
    CHECK(!n.has_value());
  }
  // The server: its random, its key share, its signature (1000: the generator works and
  // only the signer refuses).
  for (const int allow : {0, 1, 2, 1000}) {
    duo<> d;
    failing_random r{allow};
    const refusing_signer key;
    server_config<server_side<fp>, refusing_signer> scfg{
        .random = r, .clock = clock_ref(d.clock), .certificates = d.chain, .key = key};
    server<server_side<fp>, refusing_signer> s(scfg, d.sstore);
    d.make();
    REQUIRE(d.start());
    side ss;
    const bytes out = deliver(s, ss, d.ss.inbox);
    CHECK(ss.failed);
    CHECK(ss.error == alert::internal_error);
    d.cs.inbox = out;
    bytes ignore;
    feed(*d.c, d.cs, ignore);
    CHECK(d.cs.failed);
    CHECK(d.cs.from_peer);
    CHECK(d.cs.error == alert::internal_error);
  }
}

// --- Secrets wiped once used (review P10T-2, P10T-5) ------------------------------------------

namespace {

// The secrets are protected members of the connection: reached through pointers to member
// of a derived class, so the library carries no accessor for the tests.
struct peek_client : client<default_provider> {
  static auto c_hs() { return &peek_client::c_hs_; }
  static auto s_hs() { return &peek_client::s_hs_; }
  static auto master() { return &peek_client::master_; }
};
struct peek_server : server<duo<>::SP, p256_signer> {
  static auto c_hs() { return &peek_server::c_hs_; }
  static auto s_hs() { return &peek_server::s_hs_; }
  static auto master() { return &peek_server::master_; }
};

template <std::size_t N>
bool all_zero(std::span<const std::byte, N> s) {
  for (auto b : s)
    if (b != std::byte{0})
      return false;
  return true;
}

// The X25519 private key of public key `pub` that `obj` holds, at any offset, if any.
std::optional<std::array<std::byte, 32>> find_x25519_key(std::span<const std::byte> obj,
                                                         std::span<const std::byte> pub) {
  const std::byte base[32] = {std::byte{9}};
  for (std::size_t i = 0; i + 32 <= obj.size(); ++i) {
    std::array<std::byte, 32> out;
    crypto::x25519_function(out, std::span<const std::byte, 32>(obj.data() + i, 32), base);
    if (std::memcmp(out.data(), pub.data(), 32) == 0) {
      std::array<std::byte, 32> key;
      std::memcpy(key.data(), obj.data() + i, 32);
      return key;
    }
  }
  return std::nullopt;
}

// Whether `obj` holds `key` at any offset, as X25519 reads it: the bits the scalar's
// clamping replaces (RFC 7748 5) may differ, so a clamped or unclamped copy is found as
// well. Every window that is a private key of the same public key is one of these (the
// other scalars with that public key lie outside the clamped range); a byte compare, not
// a scalar multiplication per offset (8.8 s of the test's 11 at -O0).
bool holds_x25519_key(std::span<const std::byte> obj, const std::array<std::byte, 32>& key) {
  for (std::size_t i = 0; i + 32 <= obj.size(); ++i) {
    const std::byte* w = obj.data() + i;
    if (((w[0] ^ key[0]) & std::byte{0xf8}) == std::byte{0} &&
        std::memcmp(w + 1, key.data() + 1, 30) == 0 &&
        ((w[31] ^ key[31]) & std::byte{0x3f}) == std::byte{0})
      return true;
  }
  return false;
}

} // namespace

TEST_CASE("connection: the client wipes its handshake and master secrets and its ECDHE key "
          "after the handshake") {
  duo<> d;
  d.make();
  REQUIRE(d.start());
  const bytes ch_record = d.ss.inbox;
  auto f = frame_record(ch_record);
  REQUIRE(f.has_value());
  client_hello ch;
  REQUIRE(parse_client_hello(std::span(ch_record).subspan(5 + 4, f->size - 9), ch).has_value());
  key_share_list shares;
  REQUIRE(parse_key_share_client(ch.extensions.find(ext::key_share)->data, shares).has_value());
  const auto pub = shares.entries[0].key_exchange;
  REQUIRE(pub.size() == 32);
  const std::span<const std::byte> obj(reinterpret_cast<const std::byte*>(&*d.c), sizeof(*d.c));
  const auto key = find_x25519_key(obj, pub); // the scan finds the key while it is in use
  REQUIRE(key.has_value());
  REQUIRE(holds_x25519_key(obj, *key));
  pump(*d.c, d.cs, *d.s, d.ss);
  REQUIRE(d.connected());
  CHECK(all_zero(((*d.c).*peek_client::c_hs()).view()));
  CHECK(all_zero(((*d.c).*peek_client::s_hs()).view()));
  CHECK(all_zero(((*d.c).*peek_client::master()).view()));
  CHECK(!holds_x25519_key(obj, *key));
}

TEST_CASE("connection: the server wipes its handshake and master secrets after the handshake") {
  duo<> d;
  d.make();
  REQUIRE(d.start());
  feed(*d.s, d.ss, d.cs.inbox); // the ClientHello; the server's flight
  REQUIRE(!d.ss.failed);
  CHECK(all_zero(((*d.s).*peek_server::s_hs()).view()));  // its flight is out
  CHECK(!all_zero(((*d.s).*peek_server::c_hs()).view())); // the client's Finished is due
  CHECK(!all_zero(((*d.s).*peek_server::master()).view()));
  pump(*d.c, d.cs, *d.s, d.ss);
  REQUIRE(d.connected());
  CHECK(all_zero(((*d.s).*peek_server::c_hs()).view()));
  CHECK(all_zero(((*d.s).*peek_server::s_hs()).view()));
  CHECK(all_zero(((*d.s).*peek_server::master()).view()));
}

// --- Alerts (review P10T-4) --------------------------------------------------------------------

TEST_CASE("connection: a client's plaintext alert after a refused ServerHello is the peer's "
          "alert at the server") {
  duo<> d;
  bool done = false;
  d.run([&](bool to_client, bytes& b) {
    if (to_client && !done && b.size() > 5 + 4 + 2 + 32 + 1) {
      b[5 + 4 + 2 + 32 + 1] ^= std::byte{1}; // the session ID echo
      done = true;
    }
  });
  CHECK(d.cs.failed);
  CHECK(d.cs.error == alert::illegal_parameter);
  REQUIRE(d.ss.failed);
  CHECK(d.ss.from_peer);
  CHECK(d.ss.error == alert::illegal_parameter);
}

// RFC 8446 C.4: a client SHOULD NOT reuse a ticket, since the identity links the
// connections that carry it. The client keeps no sessions: it offers `config.resume` as
// given, each time, and each connection hands back fresh tickets (event::ticket,
// client::ticket()). Using each once is the caller's: it replaces the session it offered
// with the fresh one. A caller that does not gets linkable connections, which this shows.
TEST_CASE("connection: the client offers the session it is given; using a ticket once is "
          "the caller's (survey 170)") {
  duo<> d;
  kept k;
  first_connection(d, k);
  const auto carries = [](const bytes& hello, const bytes& ticket) {
    return std::search(hello.begin(), hello.end(), ticket.begin(), ticket.end()) != hello.end();
  };
  const auto resume_with = [&](kept& from, bytes& hello) {
    d.ccfg.resume = &from.s;
    d.make();
    REQUIRE(d.start());
    hello = d.ss.inbox;
    pump(*d.c, d.cs, *d.s, d.ss);
    REQUIRE(d.connected());
    CHECK(d.c->resumed());
  };
  // The same session twice: both connections carry the same identity, and both resume.
  bytes hello1, hello2;
  resume_with(k, hello1);
  REQUIRE(d.cs.saw(event::ticket));
  kept fresh;
  fresh.keep(d.c->ticket(), d.cs.last_ticket);
  resume_with(k, hello2);
  CHECK(carries(hello1, k.ticket));
  CHECK(carries(hello2, k.ticket));
  // The caller that swaps in the fresh ticket offers an identity not seen before.
  CHECK(to_hex(fresh.ticket) != to_hex(k.ticket));
  bytes hello3;
  resume_with(fresh, hello3);
  CHECK(!carries(hello3, k.ticket));
  CHECK(carries(hello3, fresh.ticket));
}
