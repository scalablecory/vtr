// Peer misbehaviour: each wrong message, order, extension, value, signature and Finished
// a peer can send, against the client (a server played by hand, rogue.hpp) and the server
// (a client played by hand), with the alert RFC 8446 names for each. Every refusal is
// checked on the wire too: the alert record the state machine wrote.
#include "rogue.hpp"
#include <array>
#include <cstring>
#include <string>
#include <vtr/crypto/ecdh.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/server.hpp>

using namespace vtr;
using namespace vtr::tls;
using namespace vtr::tls::testing;

namespace {

using p256_signer = crypto::ecdsa_p256_sha256::signer;
p256_signer p256_key() {
  return *p256_signer::from_private(std::span<const std::byte, 32>(cert("key_p256").data(), 32));
}

bytes to_bytes(std::span<const std::byte> s) { return bytes(s.begin(), s.end()); }

// The alert a failed side wrote last: its description, if `out` ends with a plaintext
// alert record (before keys); for protected records the test trusts the step.
bool wrote_plain_alert(const bytes& out, alert a) {
  return out.size() >= 7 && out[out.size() - 7] == std::byte{21} &&
         out[out.size() - 1] == static_cast<std::byte>(a);
}

// --- The client against a server played by hand ------------------------------------------

using cp1 = provider<suite_list<aes_128_gcm_sha256>, group_list<x25519>, default_schemes>;

template <class CP = cp1>
struct client_rig_t {
  fixed_clock clock;
  seeded_drbg rng{3};
  anchors trust{"root_p256"};
  x509_authenticator<default_schemes> auth{trust.list};
  bytes store = bytes(16384);
  std::vector<std::string_view> alpn;
  client_config<CP, x509_authenticator<default_schemes>> cfg{.random = rng.drbg,
                                                             .clock = clock_ref(clock),
                                                             .authenticator = auth,
                                                             .server_name = "server.test",
                                                             .middlebox_compat = false};
  std::optional<client<CP>> c;
  side cs;
  rogue r{false};
  bytes ch_msg;
  client_hello ch;
  p256_signer key = p256_key();

  void start() {
    cfg.alpn = alpn;
    c.emplace(cfg, store);
    bytes out(out_size);
    auto n = c->start(out);
    REQUIRE(n.has_value());
    auto msgs = r.read(bytes(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(*n)));
    REQUIRE(msgs.size() == 1);
    ch_msg = msgs[0];
    REQUIRE(parse_client_hello(std::span(ch_msg).subspan(4), ch).has_value());
  }
  std::span<const std::byte> client_share() {
    key_share_list l;
    REQUIRE(parse_key_share_client(ch.extensions.find(ext::key_share)->data, l).has_value());
    return l.entries[0].key_exchange;
  }
  server_hello_spec sh_spec() {
    server_hello_spec s;
    s.key_share = {group_code::x25519, r.pub()};
    return s;
  }
  // Sends a ServerHello; with `keys`, hashes it and derives the handshake keys (from
  // `psk` too, for a resumed handshake).
  bytes hello(const server_hello_spec& s, bool keys = true, std::span<const std::byte> psk = {}) {
    const bytes sh = server_hello_message(s, ch.legacy_session_id);
    if (keys) {
      r.hash(sh);
      r.derive(client_share(), psk);
    }
    return send(rogue::plain(content_type::handshake, sh));
  }
  bytes hello() { return hello(sh_spec()); }
  bytes send(const bytes& records) { return deliver(*c, cs, records); }

  bytes ee(std::initializer_list<bytes> exts = {}) {
    return message(handshake_type::encrypted_extensions, [&](writer& w) {
      const auto e = w.open(2);
      for (const auto& x : exts)
        w.bytes(x);
      w.close(e, 0, 0xffff);
    });
  }
  bytes certificate(std::initializer_list<std::span<const std::byte>> chain,
                    const bytes& context = {}, const bytes& entry_ext = {}) {
    return message(handshake_type::certificate, [&](writer& w) {
      w.vector(1, context, 0, 255);
      const auto l = w.open(3);
      for (const auto der : chain) {
        w.vector(3, der, 1, 0xffffff);
        w.vector(2, entry_ext, 0, 0xffff);
      }
      w.close(l, 0, 0xffffff);
    });
  }
  bytes certificate() { return certificate({cert("leaf_p256")}); }
  // A CertificateVerify over the transcript as it stands.
  bytes cv(std::uint16_t scheme = scheme_code::ecdsa_secp256r1_sha256, bool corrupt = false) {
    std::byte content[max_signed_content];
    const std::size_t n = certificate_verify_content(r.t.current(), content);
    auto sig = key.sign(rng.drbg, std::span<const std::byte>(content, n));
    REQUIRE(sig.has_value());
    bytes s = to_bytes(sig->view());
    if (corrupt)
      s[s.size() / 2] ^= std::byte{1};
    return message(handshake_type::certificate_verify, [&](writer& w) {
      w.u16(scheme);
      w.vector(2, s, 1, 0xffff);
    });
  }
  // Hashes each message and seals them in one record.
  bytes seal_all(std::initializer_list<bytes> msgs) { return r.flight(msgs); }
  // Builds and hashes the messages one at a time (a CertificateVerify needs the transcript
  // through the Certificate).
  bytes full_flight(bool corrupt_fin = false) {
    bytes content;
    for (auto m : {ee(), certificate()}) {
      r.hash(m);
      content.insert(content.end(), m.begin(), m.end());
    }
    const bytes v = cv();
    r.hash(v);
    content.insert(content.end(), v.begin(), v.end());
    bytes fin = r.finished();
    if (corrupt_fin)
      fin.back() ^= std::byte{1};
    r.hash(fin);
    content.insert(content.end(), fin.begin(), fin.end());
    return r.seal(content_type::handshake, content);
  }
  void expect_fail(alert a) {
    CHECK(cs.failed);
    CHECK(!cs.from_peer);
    CHECK(cs.error == a);
    CHECK(c->failed());
  }
};
using client_rig = client_rig_t<>;

} // namespace

TEST_CASE("client: the hand-played server completes a handshake (the rig's control)") {
  client_rig t;
  t.start();
  CHECK(t.hello().empty());
  const bytes fin = t.send(t.full_flight());
  CHECK(t.cs.done);
  // The client's Finished verifies against the rogue's transcript.
  const auto msgs = t.r.read(fin);
  REQUIRE(msgs.size() == 1);
}

TEST_CASE("client: a ServerHello without supported_versions is TLS 1.2: protocol_version") {
  client_rig t;
  t.start();
  auto s = t.sh_spec();
  s.versions = false;
  const bytes out = t.hello(s, false);
  t.expect_fail(alert::protocol_version);
  CHECK(wrote_plain_alert(out, alert::protocol_version));
}

TEST_CASE("client: the downgrade sentinels are refused with illegal_parameter") {
  for (const std::byte last : {std::byte{1}, std::byte{0}}) {
    client_rig t;
    t.start();
    auto s = t.sh_spec();
    s.versions = false;
    const char sentinel[] = "DOWNGRD";
    for (int i = 0; i < 7; ++i)
      s.random[24 + i] = static_cast<std::byte>(sentinel[i]);
    s.random[31] = last;
    const bytes out = t.hello(s, false);
    t.expect_fail(alert::illegal_parameter);
    CHECK(wrote_plain_alert(out, alert::illegal_parameter));
  }
}

TEST_CASE("client: supported_versions other than TLS 1.3 is illegal_parameter") {
  client_rig t;
  t.start();
  auto s = t.sh_spec();
  s.version = tls12;
  (void)t.hello(s, false);
  t.expect_fail(alert::illegal_parameter);
}

TEST_CASE("client: a ServerHello or HelloRetryRequest whose legacy_version is not 0x0303 is "
          "illegal_parameter (4.1.3)") {
  for (const bool hrr : {false, true}) {
    client_rig t;
    t.start();
    auto s = t.sh_spec();
    s.legacy_version = tls13;
    s.hrr = hrr; // a retry that would otherwise be valid: it asks only for a cookie
    const bytes cookie(8, std::byte{0xc0});
    if (hrr)
      s.extra.push_back(ext_bytes([&](writer& w) { write_cookie(w, cookie); }));
    (void)t.hello(s, false);
    t.expect_fail(alert::illegal_parameter);
  }
}

TEST_CASE("client: a selected PSK identity it did not offer is illegal_parameter (4.2.11)") {
  client_rig t;
  const bytes ticket{std::byte{0xaa}, std::byte{0xbb}};
  session resume;
  resume.suite = aes_128_gcm_sha256::code;
  resume.psk_size = 32;
  resume.ticket = ticket;
  resume.lifetime = 60;
  resume.received_ms = t.clock.ms;
  const auto binding = detail::session_binding<crypto::sha256>("server.test", {});
  std::memcpy(resume.name_binding.data(), binding.data(), 32);
  t.cfg.resume = &resume;
  t.start();
  REQUIRE(t.ch.extensions.find(ext::pre_shared_key) != nullptr);
  auto s = t.sh_spec();
  s.extra.push_back(ext_bytes([](writer& w) { write_pre_shared_key_server(w, 1); }));
  (void)t.hello(s, false);
  t.expect_fail(alert::illegal_parameter);
}

TEST_CASE("client: a session ID echo that is not ours is illegal_parameter") {
  client_rig t;
  t.start();
  auto s = t.sh_spec();
  s.session_id = bytes(32, std::byte{9});
  (void)t.hello(s, false);
  t.expect_fail(alert::illegal_parameter);
}

TEST_CASE("client: a cipher suite not offered is illegal_parameter") {
  client_rig t;
  t.start();
  auto s = t.sh_spec();
  s.suite = aes_256_gcm_sha384::code;
  (void)t.hello(s, false);
  t.expect_fail(alert::illegal_parameter);
}

TEST_CASE("client: extensions it did not send are unsupported_extension") {
  { // an unknown type
    client_rig t;
    t.start();
    auto s = t.sh_spec();
    s.extra.push_back(raw_ext(0x1234, {}));
    (void)t.hello(s, false);
    t.expect_fail(alert::unsupported_extension);
  }
  { // pre_shared_key with no PSK offered
    client_rig t;
    t.start();
    auto s = t.sh_spec();
    s.extra.push_back(ext_bytes([](writer& w) { write_pre_shared_key_server(w, 0); }));
    (void)t.hello(s, false);
    t.expect_fail(alert::unsupported_extension);
  }
}

TEST_CASE("client: no key_share is missing_extension; another group or a bad point is "
          "illegal_parameter") {
  {
    client_rig t;
    t.start();
    auto s = t.sh_spec();
    s.share = false;
    (void)t.hello(s, false);
    t.expect_fail(alert::missing_extension);
  }
  {
    client_rig t;
    t.start();
    auto s = t.sh_spec();
    s.key_share.group = group_code::secp256r1;
    (void)t.hello(s, false);
    t.expect_fail(alert::illegal_parameter);
  }
  {
    client_rig t;
    t.start();
    auto s = t.sh_spec();
    const bytes zero(32);
    s.key_share = {group_code::x25519, zero}; // small order: the shared secret is all zero
    (void)t.hello(s, false);
    t.expect_fail(alert::illegal_parameter);
  }
}

TEST_CASE("client: HelloRetryRequest rules (4.1.4)") {
  { // naming the group already shared
    client_rig t;
    t.start();
    auto s = t.sh_spec();
    s.hrr = true;
    s.hrr_group = group_code::x25519;
    (void)t.hello(s, false);
    t.expect_fail(alert::illegal_parameter);
  }
  { // naming a group not offered
    client_rig t;
    t.start();
    auto s = t.sh_spec();
    s.hrr = true;
    s.hrr_group = group_code::secp384r1;
    (void)t.hello(s, false);
    t.expect_fail(alert::illegal_parameter);
  }
  { // changing nothing: no key_share, no cookie
    client_rig t;
    t.start();
    auto s = t.sh_spec();
    s.hrr = true;
    (void)t.hello(s, false);
    t.expect_fail(alert::illegal_parameter);
  }
  { // an extension not sent (the cookie is the exception, below)
    client_rig t;
    t.start();
    auto s = t.sh_spec();
    s.hrr = true;
    s.extra.push_back(raw_ext(0x1234, {}));
    (void)t.hello(s, false);
    t.expect_fail(alert::unsupported_extension);
  }
}

TEST_CASE("client: a cookie-only HelloRetryRequest is answered with the cookie and the same "
          "share; a second one is unexpected_message") {
  client_rig t;
  t.start();
  auto s = t.sh_spec();
  s.hrr = true;
  const bytes cookie(40, std::byte{0xc0});
  s.extra.push_back(ext_bytes([&](writer& w) { write_cookie(w, cookie); }));
  const bytes ch2_rec = t.hello(s, false);
  CHECK(!t.cs.failed);
  rogue reader(false);
  auto msgs = reader.read(ch2_rec);
  REQUIRE(msgs.size() == 1);
  client_hello ch2;
  REQUIRE(parse_client_hello(std::span(msgs[0]).subspan(4), ch2).has_value());
  const extension* ck = ch2.extensions.find(ext::cookie);
  REQUIRE(ck != nullptr);
  CHECK_EQ(to_hex(*parse_cookie(ck->data)), to_hex(cookie));
  CHECK_EQ(to_hex(ch2.extensions.find(ext::key_share)->data),
           to_hex(t.ch.extensions.find(ext::key_share)->data));
  CHECK_EQ(to_hex(ch2.random), to_hex(t.ch.random));
  (void)t.hello(s, false); // a second HelloRetryRequest
  t.expect_fail(alert::unexpected_message);
}

TEST_CASE("client: after a HelloRetryRequest, the ServerHello keeps its suite and group") {
  using cp2 = provider<default_suites, group_list<x25519, secp256r1>, default_schemes>;
  for (int variant = 0; variant < 2; ++variant) {
    fixed_clock clock;
    seeded_drbg rng{5};
    anchors trust{"root_p256"};
    x509_authenticator<default_schemes> auth{trust.list};
    bytes store(16384);
    client_config<cp2, x509_authenticator<default_schemes>> cfg{.random = rng.drbg,
                                                                .clock = clock_ref(clock),
                                                                .authenticator = auth,
                                                                .server_name = "server.test",
                                                                .middlebox_compat = false};
    client<cp2> c(cfg, store);
    side cs;
    bytes out(out_size);
    auto n = c.start(out);
    REQUIRE(n.has_value());
    rogue r(false);
    const auto ch_msg = r.read(bytes(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(*n)));
    client_hello ch;
    REQUIRE(parse_client_hello(std::span(ch_msg[0]).subspan(4), ch).has_value());
    server_hello_spec h;
    h.hrr = true;
    h.hrr_group = group_code::secp256r1;
    (void)deliver(
        c, cs,
        rogue::plain(content_type::handshake, server_hello_message(h, ch.legacy_session_id)));
    REQUIRE(!cs.failed);
    server_hello_spec s;
    // A valid share for the named group, so only the suite is wrong in variant 0.
    std::array<std::byte, 32> d{};
    d[31] = std::byte{7};
    const auto p256 = crypto::ecdh_p256::from_private(d);
    REQUIRE(p256.has_value());
    s.key_share = {group_code::secp256r1, p256->public_key()};
    if (variant == 0)
      s.suite = aes_256_gcm_sha384::code; // not the HelloRetryRequest's suite
    else
      s.key_share = {group_code::x25519, r.pub()}; // not the group it named
    (void)deliver(
        c, cs,
        rogue::plain(content_type::handshake, server_hello_message(s, ch.legacy_session_id)));
    CHECK(cs.failed);
    CHECK(cs.error == alert::illegal_parameter);
  }
}

TEST_CASE("client: EncryptedExtensions it did not ask for") {
  { // early_data: this client never sends early data
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee({raw_ext(ext::early_data, {})})}));
    t.expect_fail(alert::unsupported_extension);
  }
  { // ALPN without having offered it
    client_rig t;
    t.start();
    (void)t.hello();
    const std::string_view h2[] = {"h2"};
    (void)t.send(t.seal_all({t.ee({ext_bytes([&](writer& w) { write_alpn(w, h2); })})}));
    t.expect_fail(alert::unsupported_extension);
  }
  { // an unknown type
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee({raw_ext(0x4444, {})})}));
    t.expect_fail(alert::unsupported_extension);
  }
  { // server_name with data
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee({raw_ext(ext::server_name, bytes{std::byte{0}})})}));
    t.expect_fail(alert::decode_error);
  }
}

TEST_CASE("client: ALPN: a protocol not offered is illegal_parameter; one offered is kept") {
  {
    client_rig t;
    t.alpn = {"h2", "http/1.1"};
    t.start();
    (void)t.hello();
    const std::string_view spdy[] = {"spdy/3"};
    (void)t.send(t.seal_all({t.ee({ext_bytes([&](writer& w) { write_alpn(w, spdy); })})}));
    t.expect_fail(alert::illegal_parameter);
  }
  {
    client_rig t;
    t.alpn = {"h2", "http/1.1"};
    t.start();
    (void)t.hello();
    const std::string_view h11[] = {"http/1.1"};
    bytes content;
    for (auto m : {t.ee({ext_bytes([&](writer& w) { write_alpn(w, h11); })}), t.certificate()}) {
      t.r.hash(m);
      content.insert(content.end(), m.begin(), m.end());
    }
    for (auto m : {t.cv()}) {
      t.r.hash(m);
      content.insert(content.end(), m.begin(), m.end());
    }
    const bytes fin = t.r.finished();
    content.insert(content.end(), fin.begin(), fin.end());
    (void)t.send(t.r.seal(content_type::handshake, content));
    CHECK(t.cs.done);
    CHECK_EQ(std::string(t.c->alpn()), "http/1.1");
  }
}

TEST_CASE("client: Certificate rules") {
  { // a request context in the handshake
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee(), t.certificate({cert("leaf_p256")}, bytes{std::byte{1}})}));
    t.expect_fail(alert::illegal_parameter);
  }
  { // no certificate (4.4.2.4)
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee(), t.certificate({})}));
    t.expect_fail(alert::decode_error);
  }
  { // an entry extension (none requested)
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee(), t.certificate({cert("leaf_p256")}, {}, raw_ext(5, {}))}));
    t.expect_fail(alert::unsupported_extension);
  }
  { // more certificates than the authenticator takes
    client_rig t;
    t.start();
    (void)t.hello();
    const auto l = cert("leaf_p256");
    (void)t.send(t.seal_all({t.ee(), t.certificate({l, l, l, l, l, l, l, l, l})}));
    t.expect_fail(alert::certificate_unknown);
  }
}

TEST_CASE("client: an expired, wrong-host or untrusted certificate is refused") {
  struct row {
    const char* leaf;
    alert expected;
  };
  for (const row& r : {row{"leaf_expired", alert::certificate_expired},
                       row{"leaf_other_host", alert::bad_certificate},
                       row{"leaf_rsa_signed", alert::unknown_ca}}) {
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee(), t.certificate({cert(r.leaf)})}));
    t.expect_fail(r.expected);
  }
}

TEST_CASE("client: a provider without RSA refuses an RSA-signed chain") {
  using norsa = scheme_list<ecdsa_secp256r1_sha256, ed25519, ecdsa_secp384r1_sha384>;
  using cp = provider<suite_list<aes_128_gcm_sha256>, group_list<x25519>, norsa>;
  fixed_clock clock;
  seeded_drbg rng{6};
  anchors trust{"root_rsa"};
  x509_authenticator<norsa> auth{trust.list};
  bytes store(16384);
  client_config<cp, x509_authenticator<norsa>> cfg{.random = rng.drbg,
                                                   .clock = clock_ref(clock),
                                                   .authenticator = auth,
                                                   .server_name = "server.test",
                                                   .middlebox_compat = false};
  client<cp, x509_authenticator<norsa>> c(cfg, store);
  bytes out(out_size);
  auto n = c.start(out);
  REQUIRE(n.has_value());
  rogue r(false);
  const auto ch_msg = r.read(bytes(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(*n)));
  client_hello ch;
  REQUIRE(parse_client_hello(std::span(ch_msg[0]).subspan(4), ch).has_value());
  // It does not offer RSA schemes.
  auto algs = parse_signature_algorithms(ch.extensions.find(ext::signature_algorithms)->data);
  CHECK(!algs->contains(scheme_code::rsa_pkcs1_sha256));
  key_share_list l;
  REQUIRE(parse_key_share_client(ch.extensions.find(ext::key_share)->data, l).has_value());
  server_hello_spec s;
  s.key_share = {group_code::x25519, r.pub()};
  const bytes sh = server_hello_message(s, ch.legacy_session_id);
  r.hash(sh);
  r.derive(l.entries[0].key_exchange);
  side cs;
  (void)deliver(c, cs, rogue::plain(content_type::handshake, sh));
  const bytes ee = message(handshake_type::encrypted_extensions, [](writer& w) { w.u16(0); });
  const bytes certm = message(handshake_type::certificate, [&](writer& w) {
    w.u8(0);
    const auto lst = w.open(3);
    w.vector(3, cert("leaf_rsa_signed"), 1, 0xffffff);
    w.u16(0);
    w.close(lst, 0, 0xffffff);
  });
  (void)deliver(c, cs, r.flight({ee, certm}));
  CHECK(cs.failed);
  CHECK(cs.error == alert::bad_certificate); // x509: the signature does not verify
  CHECK(auth.last_error() == x509::error::bad_signature);
}

TEST_CASE("client: CertificateVerify rules") {
  { // a scheme not offered
    client_rig t;
    t.start();
    (void)t.hello();
    const bytes e = t.ee(), c = t.certificate();
    t.r.hash(e);
    t.r.hash(c);
    const bytes v = t.cv(0x0201); // rsa_pkcs1_sha1
    bytes content = e;
    content.insert(content.end(), c.begin(), c.end());
    content.insert(content.end(), v.begin(), v.end());
    (void)t.send(t.r.seal(content_type::handshake, content));
    t.expect_fail(alert::illegal_parameter);
  }
  { // an offered scheme that is for certificates only
    client_rig t;
    t.start();
    (void)t.hello();
    const bytes e = t.ee(), c = t.certificate();
    t.r.hash(e);
    t.r.hash(c);
    const bytes v = t.cv(scheme_code::rsa_pkcs1_sha256);
    bytes content = e;
    content.insert(content.end(), c.begin(), c.end());
    content.insert(content.end(), v.begin(), v.end());
    (void)t.send(t.r.seal(content_type::handshake, content));
    t.expect_fail(alert::illegal_parameter);
  }
  for (int variant = 0; variant < 3; ++variant) {
    client_rig t;
    t.start();
    (void)t.hello();
    const bytes e = t.ee(), c = t.certificate();
    t.r.hash(e);
    t.r.hash(c);
    bytes v;
    if (variant == 0)
      v = t.cv(scheme_code::ecdsa_secp256r1_sha256, true); // a flipped bit
    else if (variant == 1)
      v = t.cv(scheme_code::ed25519); // a scheme the key cannot have made
    else {
      t.r.hash(bytes{std::byte{1}}); // signed over another transcript
      v = t.cv();
    }
    bytes content = e;
    content.insert(content.end(), c.begin(), c.end());
    content.insert(content.end(), v.begin(), v.end());
    (void)t.send(t.r.seal(content_type::handshake, content));
    t.expect_fail(alert::decrypt_error);
  }
}

TEST_CASE("client: a server Finished that does not verify is decrypt_error") {
  client_rig t;
  t.start();
  (void)t.hello();
  (void)t.send(t.full_flight(true));
  t.expect_fail(alert::decrypt_error);
}

TEST_CASE("client: messages out of order are unexpected_message") {
  { // Certificate before EncryptedExtensions
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.certificate()}));
    t.expect_fail(alert::unexpected_message);
  }
  { // Finished without Certificate and CertificateVerify (no PSK)
    client_rig t;
    t.start();
    (void)t.hello();
    const bytes e = t.ee();
    t.r.hash(e);
    const bytes f = t.r.finished();
    bytes content = e;
    content.insert(content.end(), f.begin(), f.end());
    (void)t.send(t.r.seal(content_type::handshake, content));
    t.expect_fail(alert::unexpected_message);
  }
  { // CertificateVerify before Certificate
    client_rig t;
    t.start();
    (void)t.hello();
    const bytes e = t.ee();
    t.r.hash(e);
    const bytes v = t.cv();
    bytes content = e;
    content.insert(content.end(), v.begin(), v.end());
    (void)t.send(t.r.seal(content_type::handshake, content));
    t.expect_fail(alert::unexpected_message);
  }
  { // two Certificates
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee(), t.certificate(), t.certificate()}));
    t.expect_fail(alert::unexpected_message);
  }
  { // a NewSessionTicket during the handshake
    client_rig t;
    t.start();
    (void)t.hello();
    const bytes nst = message(handshake_type::new_session_ticket, [](writer& w) {
      w.u32(60);
      w.u32(0);
      w.u8(0);
      w.u16(1);
      w.u8(1);
      w.u16(0);
    });
    (void)t.send(t.seal_all({t.ee(), nst}));
    t.expect_fail(alert::unexpected_message);
  }
  { // a second ServerHello (in plaintext, after the keys changed)
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(rogue::plain(content_type::handshake,
                              server_hello_message(t.sh_spec(), t.ch.legacy_session_id)));
    t.expect_fail(alert::unexpected_message);
  }
  { // application data before the handshake keyed it
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.r.seal(content_type::application_data, bytes{std::byte{1}}));
    t.expect_fail(alert::unexpected_message);
  }
}

TEST_CASE("client: a message that does not end at a key change is unexpected_message (5.1)") {
  { // the ServerHello shares its record with the next message
    client_rig t;
    t.start();
    auto sh = server_hello_message(t.sh_spec(), t.ch.legacy_session_id);
    const bytes extra = t.ee();
    bytes content = sh;
    content.insert(content.end(), extra.begin(), extra.end());
    (void)t.send(rogue::plain(content_type::handshake, content));
    t.expect_fail(alert::unexpected_message);
  }
  { // the server's Finished is followed by another message in its record
    client_rig t;
    t.start();
    (void)t.hello();
    bytes content;
    for (auto m : {t.ee(), t.certificate()}) {
      t.r.hash(m);
      content.insert(content.end(), m.begin(), m.end());
    }
    const bytes v = t.cv();
    t.r.hash(v);
    content.insert(content.end(), v.begin(), v.end());
    const bytes fin = t.r.finished();
    content.insert(content.end(), fin.begin(), fin.end());
    const bytes ku = message(handshake_type::key_update, [](writer& w) { w.u8(0); });
    content.insert(content.end(), ku.begin(), ku.end());
    (void)t.send(t.r.seal(content_type::handshake, content));
    t.expect_fail(alert::unexpected_message);
  }
}

TEST_CASE("client: a CertificateRequest is answered with an empty Certificate") {
  client_rig t;
  t.start();
  (void)t.hello();
  const std::uint16_t schemes[] = {scheme_code::ecdsa_secp256r1_sha256};
  const bytes cr = message(handshake_type::certificate_request, [&](writer& w) {
    w.u8(0);
    const auto e = w.open(2);
    write_signature_algorithms(w, ext::signature_algorithms, schemes);
    w.close(e, 2, 0xffff);
  });
  bytes content;
  for (auto m : {t.ee(), cr, t.certificate()}) {
    t.r.hash(m);
    content.insert(content.end(), m.begin(), m.end());
  }
  const bytes v = t.cv();
  t.r.hash(v);
  content.insert(content.end(), v.begin(), v.end());
  const bytes fin = t.r.finished();
  t.r.hash(fin);
  content.insert(content.end(), fin.begin(), fin.end());
  const bytes out = t.send(t.r.seal(content_type::handshake, content));
  REQUIRE(t.cs.done);
  const auto msgs = t.r.read(out);
  REQUIRE(msgs.size() == 2);
  CHECK_EQ(to_hex(msgs[0]), std::string("0b00000400000000"));
  CHECK(msgs[1][0] == std::byte{20});
}

TEST_CASE("client: CertificateRequest rules") {
  { // a context in the handshake
    client_rig t;
    t.start();
    (void)t.hello();
    const std::uint16_t schemes[] = {scheme_code::ecdsa_secp256r1_sha256};
    const bytes cr = message(handshake_type::certificate_request, [&](writer& w) {
      w.u8(1);
      w.u8(7);
      const auto e = w.open(2);
      write_signature_algorithms(w, ext::signature_algorithms, schemes);
      w.close(e, 2, 0xffff);
    });
    (void)t.send(t.seal_all({t.ee(), cr}));
    t.expect_fail(alert::illegal_parameter);
  }
  { // no signature_algorithms
    client_rig t;
    t.start();
    (void)t.hello();
    const bytes cr = message(handshake_type::certificate_request, [&](writer& w) {
      w.u8(0);
      const auto e = w.open(2);
      w.u16(0x7777);
      w.u16(0);
      w.close(e, 2, 0xffff);
    });
    (void)t.send(t.seal_all({t.ee(), cr}));
    t.expect_fail(alert::missing_extension);
  }
}

namespace {
// A client rig taken through the handshake, with the rogue on application keys.
void connect(client_rig& t) {
  t.start();
  (void)t.hello();
  const bytes fin = t.send(t.full_flight());
  REQUIRE(t.cs.done);
  const auto th = t.r.t.current(); // ..server Finished (the client's is not hashed yet)
  t.r.application_keys(th);
  (void)fin;
}
bytes nst(std::uint32_t lifetime) {
  return message(handshake_type::new_session_ticket, [&](writer& w) {
    w.u32(lifetime);
    w.u32(0x01020304);
    w.u8(1);
    w.u8(0);
    w.u16(3);
    w.u8(0xaa);
    w.u8(0xbb);
    w.u8(0xcc);
    w.u16(0);
  });
}
} // namespace

TEST_CASE("client: tickets: over 7 days is illegal_parameter, zero is discarded, several in "
          "one record each make an event") {
  {
    client_rig t;
    connect(t);
    (void)t.send(t.r.seal(content_type::handshake, nst(604801)));
    t.expect_fail(alert::illegal_parameter);
  }
  {
    client_rig t;
    connect(t);
    (void)t.send(t.r.seal(content_type::handshake, nst(0)));
    CHECK(!t.cs.failed);
    CHECK(!t.cs.saw(event::ticket));
  }
  {
    client_rig t;
    connect(t);
    bytes three;
    for (int i = 0; i < 3; ++i) {
      const bytes m = nst(604800);
      three.insert(three.end(), m.begin(), m.end());
    }
    const std::size_t before = t.cs.events.size();
    (void)t.send(t.r.seal(content_type::handshake, three));
    std::size_t tickets = 0;
    for (std::size_t i = before; i < t.cs.events.size(); ++i)
      tickets += t.cs.events[i].what == event::ticket;
    CHECK_EQ(tickets, 3u);
    CHECK_EQ(t.c->ticket().lifetime, 604800u);
    CHECK_EQ(to_hex(t.cs.last_ticket), "aabbcc");
    CHECK(t.cs.inbox.empty());
  }
}

TEST_CASE("client: KeyUpdate rules: not during the handshake, alone at the end of its record, "
          "a known value") {
  const bytes ku = message(handshake_type::key_update, [](writer& w) { w.u8(0); });
  { // during the handshake
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee(), ku}));
    t.expect_fail(alert::unexpected_message);
  }
  { // followed by another message in its record (5.1: the key changes after it)
    client_rig t;
    connect(t);
    bytes content = ku;
    const bytes n = nst(60);
    content.insert(content.end(), n.begin(), n.end());
    (void)t.send(t.r.seal(content_type::handshake, content));
    t.expect_fail(alert::unexpected_message);
  }
  { // request_update 2 (4.6.3: illegal_parameter)
    client_rig t;
    connect(t);
    (void)t.send(t.r.seal(content_type::handshake,
                          message(handshake_type::key_update, [](writer& w) { w.u8(2); })));
    t.expect_fail(alert::illegal_parameter);
  }
  { // a KeyUpdate alone, then a record under the next key: accepted
    client_rig t;
    connect(t);
    (void)t.send(t.r.seal(content_type::handshake, ku));
    CHECK(!t.cs.failed);
    t.r.send->update_key(); // not requested: only the rogue's sending key changes
    (void)t.send(t.r.seal(content_type::application_data, bytes{std::byte{'x'}}));
    CHECK(!t.cs.failed);
    CHECK_EQ(t.cs.app.size(), 1u);
    CHECK_EQ(t.c->stats().key_updates_received, 1u);
    CHECK_EQ(t.c->stats().key_updates_sent, 0u);
  }
}

TEST_CASE("client: after the handshake, a CertificateRequest or a ClientHello-type message is "
          "unexpected_message") {
  for (const auto type : {handshake_type::certificate_request, handshake_type::server_hello,
                          handshake_type::finished}) {
    client_rig t;
    connect(t);
    const bytes m = message(type, [](writer& w) { w.u8(0); });
    (void)t.send(t.r.seal(content_type::handshake, m));
    t.expect_fail(alert::unexpected_message);
  }
}

TEST_CASE("client: alerts: fatal from the peer, user_canceled, close_notify") {
  {
    client_rig t;
    t.start();
    const bytes a{std::byte{2}, std::byte{40}};
    (void)t.send(rogue::plain(content_type::alert, a));
    CHECK(t.cs.failed);
    CHECK(t.cs.from_peer);
    CHECK(t.cs.error == alert::handshake_failure);
  }
  {
    client_rig t;
    connect(t);
    // A "warning" that RFC 8446 6.2 makes fatal anyway.
    (void)t.send(t.r.seal(content_type::alert, bytes{std::byte{1}, std::byte{42}}));
    CHECK(t.cs.failed);
    CHECK(t.cs.from_peer);
    CHECK(t.cs.error == alert::bad_certificate);
  }
  {
    client_rig t;
    connect(t);
    (void)t.send(t.r.seal(content_type::alert, bytes{std::byte{1}, std::byte{90}}));
    CHECK(t.cs.saw(event::peer_canceled));
    CHECK(!t.cs.failed);
    (void)t.send(t.r.seal(content_type::alert, bytes{std::byte{1}, std::byte{0}}));
    CHECK(t.cs.saw(event::peer_closed));
    // After close_notify, anything is ignored.
    (void)t.send(t.r.seal(content_type::application_data, bytes{std::byte{1}}));
    CHECK(t.cs.app.empty());
    CHECK(!t.cs.failed);
  }
}

// --- The server against a client played by hand ------------------------------------------

namespace {

using sp1 = default_provider;

template <class SP = sp1>
struct server_rig_t {
  fixed_clock clock;
  seeded_drbg rng{8};
  p256_signer key = p256_key();
  std::vector<std::span<const std::byte>> chain{cert("leaf_p256")};
  ticket_keys<> tickets;
  std::vector<std::string_view> names, alpn;
  bytes store = bytes(4096);
  server_config<SP, p256_signer> cfg{
      .random = rng.drbg, .clock = clock_ref(clock), .certificates = {}, .key = key};
  std::optional<server<SP, p256_signer>> s;
  side ss;
  rogue r{true};
  bytes ch;

  server_rig_t() { REQUIRE(tickets.rotate(rng.drbg)); }
  void make() {
    cfg.certificates = chain;
    cfg.server_names = names;
    cfg.alpn = alpn;
    cfg.tickets = ticket_ref(tickets);
    s.emplace(cfg, store);
  }
  hello_spec spec() {
    hello_spec h;
    h.share_list = {{group_code::x25519, r.pub()}};
    return h;
  }
  bytes hello(const hello_spec& h) {
    if (!s)
      make();
    ch = client_hello_message(h);
    return deliver(*s, ss, rogue::plain(content_type::handshake, ch));
  }
  // Reads the server's first flight: derives the keys from its ServerHello and checks the
  // rest decrypts. Returns the messages after the ServerHello.
  std::vector<bytes> read_flight(const bytes& out, std::span<const std::byte> psk = {}) {
    r.hash(ch);
    auto f = frame_record(out);
    REQUIRE(f.has_value());
    const bytes first(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(f->size));
    auto sh = r.read(first);
    REQUIRE(sh.size() == 1);
    server_hello parsed;
    REQUIRE(parse_server_hello(std::span(sh[0]).subspan(4), parsed).has_value());
    auto share = parse_key_share_server(parsed.extensions.find(ext::key_share)->data);
    REQUIRE(share.has_value());
    r.derive(share->key_exchange, psk);
    return r.read(bytes(out.begin() + static_cast<std::ptrdiff_t>(f->size), out.end()));
  }
  void expect_fail(alert a) {
    CHECK(ss.failed);
    CHECK(!ss.from_peer);
    CHECK(ss.error == a);
  }
};
using server_rig = server_rig_t<>;

} // namespace

TEST_CASE("server: the hand-played client completes a handshake (the rig's control)") {
  server_rig t;
  const bytes out = t.hello(t.spec());
  REQUIRE(!t.ss.failed);
  const auto msgs = t.read_flight(out);
  REQUIRE(msgs.size() == 4); // EncryptedExtensions, Certificate, CertificateVerify, Finished
  const bytes fin = t.r.finished();
  (void)deliver(*t.s, t.ss, t.r.seal(content_type::handshake, fin));
  CHECK(t.ss.done);
}

TEST_CASE("server: version rules") {
  {
    server_rig t;
    auto h = t.spec();
    h.versions = false; // a TLS 1.2 client
    const bytes out = t.hello(h);
    t.expect_fail(alert::protocol_version);
    CHECK(wrote_plain_alert(out, alert::protocol_version));
  }
  {
    server_rig t;
    auto h = t.spec();
    h.version_list = {tls12, 0x0302};
    (void)t.hello(h);
    t.expect_fail(alert::protocol_version);
  }
  { // a TLS 1.2 client with nothing of TLS 1.3: no supported_versions, groups, shares or
    // signature_algorithms, only TLS 1.2 suites (tlsfuzzer's test-tls13-session-resumption,
    // "sanity - TLS 1.2")
    server_rig t;
    auto h = t.spec();
    h.versions = h.groups = h.shares = h.sigalgs = false;
    h.suites = {0x002f, 0x00ff};
    h.extra.push_back(raw_ext(35, {})); // session_ticket
    const bytes out = t.hello(h);
    t.expect_fail(alert::protocol_version);
    CHECK(wrote_plain_alert(out, alert::protocol_version));
  }
  { // legacy_version is not used for negotiation (4.2.1)
    server_rig t;
    auto h = t.spec();
    h.legacy_version = 0x0301;
    (void)t.hello(h);
    CHECK(!t.ss.failed);
  }
  // D.5: a legacy_version of SSL 3.0 is protocol_version, and so is anything lower, even
  // with TLS 1.3 in supported_versions (tlsfuzzer's test-tls13-legacy-version).
  for (const std::uint16_t v : {std::uint16_t{0x0300}, std::uint16_t{0x0200}, std::uint16_t{0x0002},
                                std::uint16_t{0x0000}}) {
    server_rig t;
    auto h = t.spec();
    h.legacy_version = v;
    const bytes out = t.hello(h);
    t.expect_fail(alert::protocol_version);
    CHECK(wrote_plain_alert(out, alert::protocol_version));
  }
}

TEST_CASE("server: compression other than the null method is illegal_parameter") {
  for (const bytes& c : {bytes{std::byte{1}}, bytes{std::byte{0}, std::byte{1}}}) {
    server_rig t;
    auto h = t.spec();
    h.compression = c;
    (void)t.hello(h);
    t.expect_fail(alert::illegal_parameter);
  }
}

TEST_CASE("server: nothing in common is handshake_failure") {
  {
    server_rig t;
    auto h = t.spec();
    h.suites = {0x00ff, 0x1305};
    (void)t.hello(h);
    t.expect_fail(alert::handshake_failure);
  }
  {
    server_rig t;
    auto h = t.spec();
    h.group_list = {0x001e}; // x448
    const bytes x448(56, std::byte{1});
    h.share_list = {{0x001e, x448}};
    (void)t.hello(h);
    t.expect_fail(alert::handshake_failure);
  }
  {
    server_rig t;
    auto h = t.spec();
    h.scheme_list = {scheme_code::ed25519};
    (void)t.hello(h);
    t.expect_fail(alert::handshake_failure);
  }
}

TEST_CASE("server: missing extensions (9.2)") {
  for (int which = 0; which < 3; ++which) {
    server_rig t;
    auto h = t.spec();
    if (which == 0)
      h.groups = false;
    else if (which == 1)
      h.shares = false;
    else
      h.sigalgs = false;
    (void)t.hello(h);
    t.expect_fail(alert::missing_extension);
  }
  { // pre_shared_key without psk_key_exchange_modes
    server_rig t;
    auto h = t.spec();
    const bytes identity(16, std::byte{1});
    const psk_identity id{identity, 0};
    const bytes binder(32);
    const std::span<const std::byte> b(binder);
    h.extra.push_back(ext_bytes(
        [&](writer& w) { write_pre_shared_key_client(w, std::span(&id, 1), std::span(&b, 1)); }));
    (void)t.hello(h);
    t.expect_fail(alert::missing_extension);
  }
}

TEST_CASE("server: a share for a group not in supported_groups, or a bad point, is "
          "illegal_parameter") {
  {
    server_rig t;
    auto h = t.spec();
    h.group_list = {group_code::secp256r1};
    (void)t.hello(h);
    t.expect_fail(alert::illegal_parameter);
  }
  {
    server_rig t;
    auto h = t.spec();
    const bytes zero(32); // a small-order point: the shared secret is all zero
    h.share_list = {{group_code::x25519, zero}};
    (void)t.hello(h);
    t.expect_fail(alert::illegal_parameter);
  }
  {
    server_rig t;
    auto h = t.spec();
    h.group_list = {group_code::secp256r1};
    bytes point(65, std::byte{1});
    point[0] = std::byte{4};
    h.share_list = {{group_code::secp256r1, point}}; // not on the curve
    (void)t.hello(h);
    t.expect_fail(alert::illegal_parameter);
  }
  { // a share for a group the server does not implement is checked too (tlsfuzzer's
    // test-tls13-obsolete-curves, "brainpoolP256r1 in key_share and secp256r1 in
    // supported_groups (inconsistent extensions)")
    server_rig t;
    auto h = t.spec();
    const bytes junk(65, std::byte{4});
    h.group_list = {group_code::x25519};
    h.share_list.push_back({0x001a, junk});
    (void)t.hello(h);
    t.expect_fail(alert::illegal_parameter);
  }
}

TEST_CASE("server: shares for groups it does not implement are ignored, however many") {
  // tlsfuzzer's test-tls13-unrecognised-groups: 221 unassigned groups, each with a share,
  // beside X25519 (more shares than max_key_shares, none of them kept).
  server_rig t;
  auto h = t.spec();
  const key_share_entry x = h.share_list.front();
  const bytes junk(1, std::byte{0xab});
  h.group_list.clear();
  h.share_list.clear();
  for (std::uint16_t g = 34; g < 34 + 221; ++g) {
    h.group_list.push_back(g);
    h.share_list.push_back({g, junk});
  }
  h.group_list.push_back(x.group);
  h.share_list.push_back(x);
  const bytes flight = t.hello(h);
  CHECK(!t.ss.failed);
  CHECK(!t.s->hello_retried());
  CHECK_EQ(t.s->key_share_group(), x.group);
  CHECK(!flight.empty());
}

TEST_CASE("server: SNI: an unknown name is unrecognized_name; a known one, in any case, is "
          "acknowledged") {
  {
    server_rig t;
    t.names = {"server.test"};
    auto h = t.spec();
    h.sni = "other.test";
    (void)t.hello(h);
    t.expect_fail(alert::unrecognized_name);
  }
  {
    server_rig t;
    t.names = {"a.test", "server.test"};
    auto h = t.spec();
    h.sni = "SERVER.test";
    const auto msgs = t.read_flight(t.hello(h));
    REQUIRE(!msgs.empty());
    encrypted_extensions ee;
    REQUIRE(parse_encrypted_extensions(std::span(msgs[0]).subspan(4), ee).has_value());
    CHECK(ee.extensions.find(ext::server_name) != nullptr);
    CHECK_EQ(std::string(t.s->server_name()), "server.test");
  }
  { // without a list: accepted, not acknowledged
    server_rig t;
    auto h = t.spec();
    h.sni = "anything.test";
    const auto msgs = t.read_flight(t.hello(h));
    encrypted_extensions ee;
    REQUIRE(parse_encrypted_extensions(std::span(msgs[0]).subspan(4), ee).has_value());
    CHECK(ee.extensions.find(ext::server_name) == nullptr);
  }
}

TEST_CASE("server: ALPN: its preference among the client's; none in common is "
          "no_application_protocol") {
  {
    server_rig t;
    t.alpn = {"h2", "http/1.1"};
    auto h = t.spec();
    h.alpn = {"http/1.1", "h2"};
    const auto msgs = t.read_flight(t.hello(h));
    encrypted_extensions ee;
    REQUIRE(parse_encrypted_extensions(std::span(msgs[0]).subspan(4), ee).has_value());
    CHECK_EQ(std::string(*parse_alpn_selected(ee.extensions.find(ext::alpn)->data)), "h2");
    CHECK_EQ(std::string(t.s->alpn()), "h2");
  }
  {
    server_rig t;
    t.alpn = {"h2"};
    auto h = t.spec();
    h.alpn = {"spdy/3"};
    (void)t.hello(h);
    t.expect_fail(alert::no_application_protocol);
  }
}

TEST_CASE("server: after its HelloRetryRequest, the second hello must answer it") {
  for (int variant = 0; variant < 4; ++variant) {
    server_rig t;
    auto h = t.spec();
    h.group_list = {group_code::secp256r1, group_code::x25519};
    h.share_list = {}; // no share: a HelloRetryRequest for X25519 (the server's first)
    h.session_id = bytes(32, std::byte{3});
    const bytes hrr = t.hello(h);
    REQUIRE(!t.ss.failed);
    REQUIRE(t.s->hello_retried());
    // The retry, then the compatibility change_cipher_spec (the client sent a session ID).
    CHECK(hrr.size() > 6);
    CHECK_EQ(to_hex(std::span(hrr).last(6)), "140303000101");
    auto h2 = t.spec();
    h2.group_list = h.group_list;
    h2.session_id = h.session_id;
    const bytes p256_share(65, std::byte{4});
    if (variant == 0)
      h2.share_list = {{group_code::secp256r1, p256_share}}; // another group
    else if (variant == 1)
      h2.share_list.push_back({group_code::secp256r1, p256_share}); // two shares
    else if (variant == 2)
      h2.suites = {aes_256_gcm_sha384::code}; // the retry's suite dropped
    (void)deliver(*t.s, t.ss, rogue::plain(content_type::handshake, client_hello_message(h2)));
    if (variant < 3) {
      t.expect_fail(alert::illegal_parameter);
    } else {
      // A conforming second hello: the handshake goes on.
      CHECK(!t.ss.failed);
    }
  }
  { // anything but a ClientHello after the retry
    server_rig t;
    auto h = t.spec();
    h.share_list = {};
    (void)t.hello(h);
    (void)deliver(*t.s, t.ss, rogue::plain(content_type::handshake, t.r.finished()));
    t.expect_fail(alert::unexpected_message);
  }
  { // a share for a group the server does not implement, beside the requested one: still
    // not the single share 4.1.4 asks for
    server_rig t;
    auto h = t.spec();
    h.group_list.push_back(0x0a0a);
    h.share_list = {};
    (void)t.hello(h);
    REQUIRE(t.s->hello_retried());
    auto h2 = t.spec();
    const bytes junk(1, std::byte{1});
    h2.group_list = h.group_list;
    h2.share_list.push_back({0x0a0a, junk});
    (void)deliver(*t.s, t.ss, rogue::plain(content_type::handshake, client_hello_message(h2)));
    t.expect_fail(alert::illegal_parameter);
  }
  // 4.1.2: the second hello is the first but for its key_share, cookie, pre_shared_key and
  // padding (and early_data dropped); anything else changed, added, dropped or reordered is
  // illegal_parameter (tlsfuzzer's test-tls13-shuffled-extentions; Go refuses the same).
  for (int variant = 0; variant < 6; ++variant) {
    server_rig t;
    t.names = {"server.test", "other.test"};
    auto h = t.spec();
    h.share_list = {};
    h.sni = "server.test";
    h.extra.push_back(raw_ext(0x7777, bytes(3, std::byte{7})));
    (void)t.hello(h);
    REQUIRE(t.s->hello_retried());
    auto h2 = t.spec();
    h2.sni = h.sni;
    h2.extra = h.extra;
    switch (variant) {
    case 0:
      h2.sni = "other.test";
      break; // changed
    case 1:
      h2.extra.clear();
      break; // dropped
    case 2:
      h2.extra.push_back(raw_ext(0x7778, {}));
      break; // added
    case 3:
      h2.session_id = bytes(32, std::byte{1});
      break; // a fixed field
    case 4:
      h2.extra.push_back(raw_ext(21, bytes(40, std::byte{0})));
      break; // padding: free
    default:
      break; // the same
    }
    (void)deliver(*t.s, t.ss, rogue::plain(content_type::handshake, client_hello_message(h2)));
    if (variant < 4)
      t.expect_fail(alert::illegal_parameter);
    else
      CHECK(!t.ss.failed);
  }
  { // the same extensions in another order
    server_rig t;
    auto h = t.spec();
    h.share_list = {};
    h.extra = {raw_ext(0x7777, {}), raw_ext(0x7778, {})};
    (void)t.hello(h);
    REQUIRE(t.s->hello_retried());
    auto h2 = t.spec();
    h2.extra = {raw_ext(0x7778, {}), raw_ext(0x7777, {})};
    (void)deliver(*t.s, t.ss, rogue::plain(content_type::handshake, client_hello_message(h2)));
    t.expect_fail(alert::illegal_parameter);
  }
  // Early data offered in the first hello (tlsfuzzer's test-tls13-0rtt-garbage, "0-RTT,
  // HRR and early data after 2nd Client Hello"): skipped before the second hello (4.2.10);
  // the second hello may not offer it again (4.1.2), and once it has come, a record that
  // does not open is bad_record_mac, not more early data.
  for (const bool again : {false, true}) {
    server_rig t;
    auto h = t.spec();
    h.share_list = {};
    h.extra.push_back(raw_ext(ext::early_data, {}));
    (void)t.hello(h);
    REQUIRE(t.s->hello_retried());
    rogue early(true, 99); // early data under a key the server never has
    early.send.emplace(std::span<const std::byte, 32>(bytes(32, std::byte{5}).data(), 32));
    (void)deliver(*t.s, t.ss, early.seal(content_type::application_data, bytes(100)));
    REQUIRE(!t.ss.failed);
    CHECK_EQ(t.s->stats().records_dropped, 1u);
    auto h2 = t.spec();
    if (again)
      h2.extra.push_back(raw_ext(ext::early_data, {}));
    (void)deliver(*t.s, t.ss, rogue::plain(content_type::handshake, client_hello_message(h2)));
    if (again) {
      t.expect_fail(alert::illegal_parameter);
      continue;
    }
    REQUIRE(!t.ss.failed);
    (void)deliver(*t.s, t.ss, early.seal(content_type::application_data, bytes(100)));
    t.expect_fail(alert::bad_record_mac);
  }
}

TEST_CASE("server: a client Finished that does not verify is decrypt_error") {
  server_rig t;
  (void)t.read_flight(t.hello(t.spec()));
  bytes fin = t.r.finished();
  fin.back() ^= std::byte{1};
  (void)deliver(*t.s, t.ss, t.r.seal(content_type::handshake, fin));
  t.expect_fail(alert::decrypt_error);
}

TEST_CASE("server: a client Certificate, EndOfEarlyData or second ClientHello is "
          "unexpected_message") {
  for (const auto type : {handshake_type::certificate, handshake_type::end_of_early_data,
                          handshake_type::client_hello, handshake_type::key_update}) {
    server_rig t;
    (void)t.read_flight(t.hello(t.spec()));
    const bytes m = message(type, [&](writer& w) {
      if (type != handshake_type::end_of_early_data)
        w.u8(0);
    });
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::handshake, m));
    t.expect_fail(alert::unexpected_message);
  }
  { // a ClientHello followed by another message in its record (5.1)
    server_rig t;
    t.make();
    t.ch = client_hello_message(t.spec());
    bytes content = t.ch;
    const bytes extra = t.r.finished();
    content.insert(content.end(), extra.begin(), extra.end());
    (void)deliver(*t.s, t.ss, rogue::plain(content_type::handshake, content));
    t.expect_fail(alert::unexpected_message);
  }
  { // anything but a ClientHello first
    server_rig t;
    t.make();
    (void)deliver(*t.s, t.ss, rogue::plain(content_type::handshake, t.r.finished()));
    t.expect_fail(alert::unexpected_message);
  }
}

TEST_CASE("server: rejected early data is skipped within its budget, refused past it") {
  {
    server_rig t;
    auto h = t.spec();
    h.extra.push_back(raw_ext(ext::early_data, {}));
    (void)t.read_flight(t.hello(h));
    // Early data under a key the server does not have: skipped.
    rogue early(true, 99);
    early.send.emplace(std::span<const std::byte, 32>(bytes(32, std::byte{5}).data(), 32));
    (void)deliver(*t.s, t.ss, early.seal(content_type::application_data, bytes(100)));
    CHECK(!t.ss.failed);
    CHECK_EQ(t.s->stats().records_dropped, 1u);
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::handshake, t.r.finished()));
    CHECK(t.ss.done);
  }
  {
    server_rig t;
    t.cfg.early_data_skip = 50;
    auto h = t.spec();
    h.extra.push_back(raw_ext(ext::early_data, {}));
    (void)t.read_flight(t.hello(h));
    rogue early(true, 99);
    early.send.emplace(std::span<const std::byte, 32>(bytes(32, std::byte{5}).data(), 32));
    (void)deliver(*t.s, t.ss, early.seal(content_type::application_data, bytes(100)));
    t.expect_fail(alert::unexpected_message);
  }
  { // without early_data in the hello, an undecryptable record is bad_record_mac
    server_rig t;
    (void)t.read_flight(t.hello(t.spec()));
    rogue early(true, 99);
    early.send.emplace(std::span<const std::byte, 32>(bytes(32, std::byte{5}).data(), 32));
    (void)deliver(*t.s, t.ss, early.seal(content_type::application_data, bytes(100)));
    t.expect_fail(alert::bad_record_mac);
  }
}

TEST_CASE("server: after the handshake only KeyUpdate is accepted from the client") {
  for (const auto type : {handshake_type::new_session_ticket, handshake_type::client_hello,
                          handshake_type::certificate, handshake_type::finished}) {
    server_rig t;
    (void)t.read_flight(t.hello(t.spec()));
    const auto th = t.r.t.current(); // ..server Finished
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::handshake, t.r.finished()));
    REQUIRE(t.ss.done);
    t.r.application_keys(th);
    const bytes m = message(type, [](writer& w) { w.u8(0); });
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::handshake, m));
    t.expect_fail(alert::unexpected_message);
  }
  { // a KeyUpdate asking for the server's: answered under the old key, then the new one
    server_rig t;
    (void)t.read_flight(t.hello(t.spec()));
    const auto th = t.r.t.current();
    const bytes after_fin = deliver(*t.s, t.ss, t.r.seal(content_type::handshake, t.r.finished()));
    REQUIRE(t.ss.done);
    t.r.application_keys(th);
    t.r.hash_reads = false;
    (void)t.r.read(after_fin); // the NewSessionTicket
    const bytes ku = message(handshake_type::key_update, [](writer& w) { w.u8(1); });
    const bytes answer = deliver(*t.s, t.ss, t.r.seal(content_type::handshake, ku));
    CHECK(!t.ss.failed);
    t.r.send->update_key();
    const auto msgs = t.r.read(answer);
    REQUIRE(msgs.size() == 1);
    CHECK_EQ(to_hex(msgs[0]), "1800000100");
    t.r.recv->update_key();
    bytes out(out_size);
    auto w = t.s->write(as_bytes("new key"), out);
    REQUIRE(w.has_value());
    std::vector<std::pair<content_type, bytes>> app;
    (void)t.r.read(bytes(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(w->written)), &app);
    REQUIRE(app.size() == 1);
    CHECK(app[0].first == content_type::application_data);
  }
}

TEST_CASE("server: KeyUpdate requests while it sends nothing get one answer, none after "
          "close_notify (4.6.3)") {
  server_rig t;
  (void)t.read_flight(t.hello(t.spec()));
  const auto th = t.r.t.current();
  const bytes after_fin = deliver(*t.s, t.ss, t.r.seal(content_type::handshake, t.r.finished()));
  REQUIRE(t.ss.done);
  t.r.application_keys(th);
  t.r.hash_reads = false;
  (void)t.r.read(after_fin); // the NewSessionTicket
  const bytes ku = message(handshake_type::key_update, [](writer& w) { w.u8(1); });
  // Each request in its own record (a KeyUpdate ends its record), under the next key.
  const auto requests = [&](int n) {
    bytes records;
    for (int i = 0; i < n; ++i) {
      const bytes r = t.r.seal(content_type::handshake, ku);
      records.insert(records.end(), r.begin(), r.end());
      t.r.send->update_key();
    }
    return deliver(*t.s, t.ss, records);
  };
  // 40 requests: one answer (BoGo TooManyKeyUpdates; Go TestKeyUpdateSpamPostHandshakeTLS13).
  auto answer = t.r.read(requests(40));
  CHECK(!t.ss.failed);
  REQUIRE(answer.size() == 1);
  CHECK_EQ(to_hex(answer[0]), "1800000100");
  t.r.recv->update_key();
  CHECK(t.r.read(requests(3)).empty()); // still silent: no answer
  // After data is sent, the next request is answered again.
  bytes out(out_size);
  auto w = t.s->write(as_bytes("data"), out);
  REQUIRE(w.has_value());
  std::vector<std::pair<content_type, bytes>> app;
  (void)t.r.read(bytes(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(w->written)), &app);
  CHECK(app.size() == 1);
  answer = t.r.read(requests(2));
  REQUIRE(answer.size() == 1);
  t.r.recv->update_key();
  // After close_notify, a request is not answered, even the first since data was sent
  // (BoGo Shutdown-Shim-KeyUpdate).
  w = t.s->write(as_bytes("more"), out);
  REQUIRE(w.has_value());
  auto closed = t.s->close(out);
  REQUIRE(closed.has_value());
  CHECK(requests(1).empty());
  CHECK(!t.ss.failed);
}

TEST_CASE("server: alerts from the client end the handshake without an answer") {
  server_rig t;
  (void)t.read_flight(t.hello(t.spec()));
  const bytes out =
      deliver(*t.s, t.ss, t.r.seal(content_type::alert, bytes{std::byte{2}, std::byte{48}}));
  CHECK(t.ss.failed);
  CHECK(t.ss.from_peer);
  CHECK(t.ss.error == alert::unknown_ca);
  CHECK(out.empty());
}

// --- record_size_limit (RFC 8449) --------------------------------------------------------

namespace {

bytes rsl_ext(std::uint16_t v) {
  return ext_bytes([&](writer& w) { write_record_size_limit(w, v); });
}

// The sizes of the records in `b`.
std::vector<std::size_t> record_sizes(const bytes& b) {
  std::vector<std::size_t> sizes;
  for (std::size_t at = 0; at < b.size();) {
    auto f = frame_record(std::span(b).subspan(at));
    REQUIRE(f.has_value());
    REQUIRE(f->size != 0);
    sizes.push_back(f->size);
    at += f->size;
  }
  return sizes;
}

// The largest record a TLSInnerPlaintext of `limit` bytes makes (header, tag).
constexpr std::size_t record_for(std::size_t limit) { return 5 + limit + 16; }

} // namespace

TEST_CASE("client: record_size_limit is offered, checked, enforced and honoured (RFC 8449)") {
  using small = with_record_size_limit<cp1, 64>;
  using large = with_record_size_limit<cp1, 16385>;
  { // offered with the provider's value; not offered without the feature
    client_rig_t<small> t;
    t.start();
    const extension* e = t.ch.extensions.find(ext::record_size_limit);
    REQUIRE(e != nullptr);
    CHECK_EQ(*parse_record_size_limit(e->data), 64u);
    client_rig plain;
    plain.start();
    CHECK(plain.ch.extensions.find(ext::record_size_limit) == nullptr);
  }
  { // unsolicited in EncryptedExtensions
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee({rsl_ext(64)})}));
    t.expect_fail(alert::unsupported_extension);
  }
  { // under 64
    client_rig_t<small> t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee({rsl_ext(63)})}));
    t.expect_fail(alert::illegal_parameter);
  }
  { // acknowledged: a record past our limit is record_overflow
    client_rig_t<small> t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee({rsl_ext(64)})}));
    REQUIRE(!t.cs.failed);
    (void)t.send(t.seal_all({t.certificate()}));
    t.expect_fail(alert::record_overflow);
  }
  { // records of exactly our limit complete the handshake
    client_rig_t<small> t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee({rsl_ext(64)})}));
    bytes content;
    const auto add = [&](const bytes& m) {
      t.r.hash(m);
      content.insert(content.end(), m.begin(), m.end());
    };
    add(t.certificate());
    add(t.cv());
    add(t.r.finished());
    bytes records;
    for (std::size_t i = 0; i < content.size(); i += 63) {
      const bytes chunk(content.begin() + static_cast<std::ptrdiff_t>(i),
                        content.begin() +
                            static_cast<std::ptrdiff_t>(std::min(i + 63, content.size())));
      const bytes r = t.r.seal(content_type::handshake, chunk);
      records.insert(records.end(), r.begin(), r.end());
    }
    (void)t.send(records);
    CHECK(!t.cs.failed); // the Finished arrived in pieces: the key change still follows it
    CHECK(t.cs.done);
    CHECK_EQ(t.c->peer_record_size_limit(), 64u);
  }
  { // the server's limit caps what the client sends: its Finished and its data
    client_rig_t<large> t;
    t.start();
    (void)t.hello();
    bytes content;
    for (const bytes& m : {t.ee({rsl_ext(64)}), t.certificate()}) {
      t.r.hash(m);
      content.insert(content.end(), m.begin(), m.end());
    }
    const bytes v = t.cv();
    t.r.hash(v);
    content.insert(content.end(), v.begin(), v.end());
    const bytes fin = t.r.finished();
    t.r.hash(fin);
    content.insert(content.end(), fin.begin(), fin.end());
    const bytes out = t.send(t.r.seal(content_type::handshake, content));
    REQUIRE(t.cs.done);
    for (const std::size_t n : record_sizes(out))
      CHECK(n <= record_for(64));
    bytes data(200, std::byte{'d'}), wire(out_size);
    auto w = t.c->write(data, wire);
    REQUIRE(w.has_value());
    CHECK_EQ(w->consumed, 200u);
    const auto sizes =
        record_sizes(bytes(wire.begin(), wire.begin() + static_cast<std::ptrdiff_t>(w->written)));
    CHECK_EQ(sizes.size(), 4u); // 63 + 63 + 63 + 11
    for (const std::size_t n : sizes)
      CHECK(n <= record_for(64));
  }
  { // a limit above 2^14 + 1 is taken as 2^14 + 1
    client_rig_t<large> t;
    t.start();
    (void)t.hello();
    (void)t.send(t.seal_all({t.ee({rsl_ext(0xffff)})}));
    REQUIRE(!t.cs.failed);
    CHECK_EQ(t.c->peer_record_size_limit(), 16385u);
  }
}

TEST_CASE("server: record_size_limit is answered, enforced and honoured (RFC 8449)") {
  using small = with_record_size_limit<sp1, 64>;
  { // the client's limit caps every protected record; ours is answered in EE
    server_rig_t<small> t;
    auto h = t.spec();
    h.extra.push_back(rsl_ext(64));
    const bytes out = t.hello(h);
    REQUIRE(!t.ss.failed);
    const auto sizes = record_sizes(out);
    REQUIRE(sizes.size() > 3);
    for (std::size_t i = 1; i < sizes.size(); ++i) // the ServerHello is not protected
      CHECK(sizes[i] <= record_for(64));
    const auto msgs = t.read_flight(out);
    encrypted_extensions ee;
    REQUIRE(parse_encrypted_extensions(std::span(msgs[0]).subspan(4), ee).has_value());
    const extension* e = ee.extensions.find(ext::record_size_limit);
    REQUIRE(e != nullptr);
    CHECK_EQ(*parse_record_size_limit(e->data), 64u);
    CHECK_EQ(t.s->peer_record_size_limit(), 64u);
    // A record from the client past our limit: record_overflow.
    const bytes big(100, std::byte{1});
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::handshake, big));
    t.expect_fail(alert::record_overflow);
  }
  { // not offered by the client: not answered, nothing enforced
    server_rig_t<small> t;
    const bytes out = t.hello(t.spec());
    const auto msgs = t.read_flight(out);
    encrypted_extensions ee;
    REQUIRE(parse_encrypted_extensions(std::span(msgs[0]).subspan(4), ee).has_value());
    CHECK(ee.extensions.find(ext::record_size_limit) == nullptr);
    CHECK_EQ(t.s->peer_record_size_limit(), 0u);
  }
  { // under 64
    server_rig_t<small> t;
    auto h = t.spec();
    h.extra.push_back(rsl_ext(63));
    (void)t.hello(h);
    t.expect_fail(alert::illegal_parameter);
  }
  { // a server without the feature ignores the client's
    server_rig t;
    auto h = t.spec();
    h.extra.push_back(rsl_ext(64));
    const bytes out = t.hello(h);
    const auto msgs = t.read_flight(out);
    encrypted_extensions ee;
    REQUIRE(parse_encrypted_extensions(std::span(msgs[0]).subspan(4), ee).has_value());
    CHECK(ee.extensions.find(ext::record_size_limit) == nullptr);
    const auto sizes = record_sizes(out);
    CHECK(sizes.back() > record_for(64)); // its flight is in one record
  }
}

TEST_CASE("server: rejected early data larger than its record_size_limit is skipped (RFC 8446 "
          "4.2.10, RFC 8449 4)") {
  // The client sent it before it could read our limit in EncryptedExtensions.
  const auto early_then = [](auto& t, std::size_t early_size) {
    auto h = t.spec();
    h.extra.push_back(raw_ext(ext::early_data, {}));
    h.extra.push_back(rsl_ext(16385));
    (void)t.read_flight(t.hello(h));
    rogue early(true, 99);
    early.send.emplace(std::span<const std::byte, 32>(bytes(32, std::byte{5}).data(), 32));
    (void)deliver(*t.s, t.ss, early.seal(content_type::application_data, bytes(early_size)));
  };
  { // control: without the feature
    server_rig t;
    early_then(t, 200);
    CHECK(!t.ss.failed);
    CHECK_EQ(t.s->stats().records_dropped, 1u);
  }
  { // with it: skipped too, and the handshake completes
    server_rig_t<with_record_size_limit<sp1, 64>> t;
    early_then(t, 200);
    CHECK(!t.ss.failed);
    CHECK_EQ(t.s->stats().records_dropped, 1u);
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::handshake, t.r.finished()));
    CHECK(t.ss.done);
  }
  { // a record over the limit that opens (under the handshake key) is still refused
    server_rig_t<with_record_size_limit<sp1, 64>> t;
    early_then(t, 20);
    REQUIRE(!t.ss.failed);
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::handshake, bytes(100, std::byte{1})));
    t.expect_fail(alert::record_overflow);
  }
}

// --- Behaviours from other implementations' suites (rfc8446-survey.md) ------------------

TEST_CASE("server: unknown and GREASE versions in supported_versions are ignored, in any "
          "order (survey 20)") {
  for (const std::vector<std::uint16_t>& list :
       {std::vector<std::uint16_t>{0x0305, 0x7a7a, tls13, tls12},
        std::vector<std::uint16_t>{tls12, tls13, 0x0a0a, 0x0305}}) {
    server_rig t;
    auto h = t.spec();
    h.version_list = list;
    const bytes out = t.hello(h);
    REQUIRE(!t.ss.failed);
    CHECK_EQ(t.read_flight(out).size(), 4u);
  }
}

TEST_CASE("server: with no ALPN configured, the client's list is ignored (survey 98)") {
  server_rig t;
  auto h = t.spec();
  h.alpn = {"h2", "http/1.1"};
  const bytes out = t.hello(h);
  REQUIRE(!t.ss.failed);
  const auto msgs = t.read_flight(out);
  REQUIRE(!msgs.empty());
  CHECK_EQ(to_hex(msgs[0]), "080000020000"); // EncryptedExtensions without extensions
}

TEST_CASE("server: change_cipher_spec before the first ClientHello or after the client's "
          "Finished is unexpected_message (survey 134)") {
  const bytes ccs = rogue::plain(content_type::change_cipher_spec, bytes{std::byte{1}});
  {
    server_rig t;
    t.make();
    (void)deliver(*t.s, t.ss, ccs);
    t.expect_fail(alert::unexpected_message);
  }
  {
    server_rig t;
    (void)t.read_flight(t.hello(t.spec()));
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::handshake, t.r.finished()));
    REQUIRE(t.ss.done);
    (void)deliver(*t.s, t.ss, ccs);
    t.expect_fail(alert::unexpected_message);
  }
}

TEST_CASE("server: an alert between the fragments of a handshake message is "
          "unexpected_message (survey 128)") {
  server_rig t;
  t.make();
  const bytes ch = client_hello_message(t.spec());
  const bytes first(ch.begin(), ch.begin() + 20), rest(ch.begin() + 20, ch.end());
  bytes in = rogue::plain(content_type::handshake, first);
  const bytes warning = rogue::plain(content_type::alert, bytes{std::byte{1}, std::byte{90}});
  in.insert(in.end(), warning.begin(), warning.end());
  const bytes tail = rogue::plain(content_type::handshake, rest);
  in.insert(in.end(), tail.begin(), tail.end());
  (void)deliver(*t.s, t.ss, in);
  t.expect_fail(alert::unexpected_message);
}

TEST_CASE("server: an alert of an unknown description is an error, whatever its level "
          "(survey 139)") {
  for (const std::byte level : {std::byte{1}, std::byte{2}}) {
    server_rig t;
    (void)t.read_flight(t.hello(t.spec()));
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::alert, bytes{level, std::byte{0xfe}}));
    CHECK(t.ss.failed);
    CHECK(t.ss.from_peer);
    CHECK(t.s->failed());
  }
}

TEST_CASE("server: after a failure, receive reports it again and writes nothing; write is "
          "refused (survey 142)") {
  server_rig t;
  auto h = t.spec();
  h.compression = bytes{std::byte{1}};
  (void)t.hello(h);
  t.expect_fail(alert::illegal_parameter);
  bytes in = rogue::plain(content_type::handshake, client_hello_message(t.spec()));
  bytes out(out_size);
  for (int i = 0; i < 2; ++i) {
    const auto st = t.s->receive(in, out);
    CHECK(st.what == event::failed);
    CHECK(st.error == alert::illegal_parameter);
    CHECK_EQ(st.written, 0u);
    CHECK_EQ(st.consumed, 0u);
  }
  CHECK(!t.s->write(as_bytes("x"), out).has_value());
}

TEST_CASE("client: a HelloRetryRequest with another session ID echo or a suite not offered "
          "is illegal_parameter; so is a ServerHello after it without TLS 1.3 (survey 25, 47, "
          "48)") {
  const bytes cookie(8, std::byte{0xc0});
  for (int variant = 0; variant < 3; ++variant) {
    client_rig t;
    t.start();
    auto s = t.sh_spec();
    s.hrr = true;
    s.extra.push_back(ext_bytes([&](writer& w) { write_cookie(w, cookie); }));
    if (variant == 0)
      s.session_id = bytes(32, std::byte{9});
    else if (variant == 1)
      s.suite = 0x1305; // TLS_AES_128_CCM_8_SHA256, not offered
    (void)t.hello(s, false);
    if (variant < 2) {
      t.expect_fail(alert::illegal_parameter);
      continue;
    }
    REQUIRE(!t.cs.failed);
    auto sh = t.sh_spec();
    sh.versions = false;
    (void)t.hello(sh, false);
    CHECK(t.cs.failed);
    CHECK(t.cs.error == alert::protocol_version || t.cs.error == alert::illegal_parameter);
  }
}

TEST_CASE("client: a Certificate followed by Finished, without CertificateVerify, is "
          "unexpected_message (survey 70)") {
  client_rig t;
  t.start();
  (void)t.hello();
  const bytes e = t.ee(), c = t.certificate();
  t.r.hash(e);
  t.r.hash(c);
  const bytes f = t.r.finished();
  bytes content = e;
  content.insert(content.end(), c.begin(), c.end());
  content.insert(content.end(), f.begin(), f.end());
  (void)t.send(t.r.seal(content_type::handshake, content));
  t.expect_fail(alert::unexpected_message);
}

TEST_CASE("client: supported_groups in EncryptedExtensions is accepted and not acted on "
          "(survey 94)") {
  client_rig t;
  t.start();
  (void)t.hello();
  const std::uint16_t groups[] = {group_code::secp384r1, group_code::x25519};
  const bytes e = t.ee({ext_bytes([&](writer& w) { write_supported_groups(w, groups); })});
  bytes content;
  for (const auto& m : {e, t.certificate()}) {
    t.r.hash(m);
    content.insert(content.end(), m.begin(), m.end());
  }
  const bytes v = t.cv();
  t.r.hash(v);
  content.insert(content.end(), v.begin(), v.end());
  const bytes fin = t.r.finished();
  t.r.hash(fin);
  content.insert(content.end(), fin.begin(), fin.end());
  (void)t.send(t.r.seal(content_type::handshake, content));
  CHECK(!t.cs.failed);
  CHECK(t.cs.done);
}

TEST_CASE("client: a certificate that is not DER, or a P-256 signature labelled "
          "ecdsa_secp384r1_sha384, is refused (survey 67, 77)") {
  {
    client_rig t;
    t.start();
    (void)t.hello();
    const bytes garbage(40, std::byte{0x5a});
    (void)t.send(t.seal_all({t.ee(), t.certificate({garbage})}));
    CHECK(t.cs.failed);
    CHECK(t.cs.error == alert::bad_certificate || t.cs.error == alert::decode_error);
  }
  {
    client_rig t;
    t.start();
    (void)t.hello();
    const bytes e = t.ee(), c = t.certificate();
    t.r.hash(e);
    t.r.hash(c);
    const bytes v = t.cv(scheme_code::ecdsa_secp384r1_sha384);
    bytes content = e;
    content.insert(content.end(), c.begin(), c.end());
    content.insert(content.end(), v.begin(), v.end());
    (void)t.send(t.r.seal(content_type::handshake, content));
    CHECK(t.cs.failed);
    CHECK(t.cs.error == alert::decrypt_error || t.cs.error == alert::illegal_parameter);
  }
}

TEST_CASE("client: a CertificateVerify signed with the client's context string is "
          "decrypt_error (survey 69)") {
  client_rig t;
  t.start();
  (void)t.hello();
  const bytes e = t.ee(), c = t.certificate();
  t.r.hash(e);
  t.r.hash(c);
  bytes content(64, std::byte{0x20});
  for (const char ch : std::string_view("TLS 1.3, client CertificateVerify"))
    content.push_back(static_cast<std::byte>(ch));
  content.push_back(std::byte{0});
  const auto th = t.r.t.current();
  content.insert(content.end(), th.begin(), th.end());
  auto sig = t.key.sign(t.rng.drbg, content);
  REQUIRE(sig.has_value());
  const bytes s = to_bytes(sig->view());
  const bytes v = message(handshake_type::certificate_verify, [&](writer& w) {
    w.u16(scheme_code::ecdsa_secp256r1_sha256);
    w.vector(2, s, 1, 0xffff);
  });
  bytes all = e;
  all.insert(all.end(), c.begin(), c.end());
  all.insert(all.end(), v.begin(), v.end());
  (void)t.send(t.r.seal(content_type::handshake, all));
  t.expect_fail(alert::decrypt_error);
}

TEST_CASE("client: unknown extensions in a CertificateRequest are ignored (survey 86)") {
  client_rig t;
  t.start();
  (void)t.hello();
  const std::uint16_t schemes[] = {scheme_code::ecdsa_secp256r1_sha256};
  const bytes cr = message(handshake_type::certificate_request, [&](writer& w) {
    w.u8(0);
    const auto x = w.open(2);
    w.u16(0x7777);
    w.vector(2, bytes(3, std::byte{1}), 0, 0xffff);
    write_signature_algorithms(w, ext::signature_algorithms, schemes);
    w.close(x, 2, 0xffff);
  });
  (void)t.send(t.seal_all({t.ee(), cr}));
  CHECK(!t.cs.failed);
}

TEST_CASE("server: after a HelloRetryRequest, change_cipher_spec is sent once (survey 55)") {
  server_rig t;
  auto h = t.spec();
  h.session_id = bytes(32, std::byte{3}); // middlebox compatibility mode
  h.share_list = {};
  const bytes hrr = t.hello(h);
  REQUIRE(t.s->hello_retried());
  const auto types = [](const bytes& b) {
    std::vector<std::byte> v;
    for (std::size_t at = 0; at < b.size();) {
      auto f = frame_record(std::span(b).subspan(at));
      REQUIRE(f.has_value());
      v.push_back(b[at]);
      at += f->size;
    }
    return v;
  };
  const auto first = types(hrr);
  REQUIRE(first.size() == 2);
  CHECK(first[1] == std::byte{20}); // the HelloRetryRequest, then change_cipher_spec
  auto h2 = t.spec();
  h2.session_id = h.session_id;
  const bytes answer =
      deliver(*t.s, t.ss, rogue::plain(content_type::handshake, client_hello_message(h2)));
  REQUIRE(!t.ss.failed);
  for (const auto type : types(answer))
    CHECK(type != std::byte{20});
}

TEST_CASE("server: more than max_idle_records in a row that carry nothing is "
          "unexpected_message (survey 183, 184, 185)") {
  using detail::max_idle_records;
  const auto repeat = [](const bytes& one, std::size_t n) {
    bytes all;
    for (std::size_t i = 0; i < n; ++i)
      all.insert(all.end(), one.begin(), one.end());
    return all;
  };
  const auto connected = [](server_rig& t) {
    (void)t.read_flight(t.hello(t.spec()));
    const auto th = t.r.t.current();
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::handshake, t.r.finished()));
    REQUIRE(t.ss.done);
    t.r.application_keys(th);
  };
  for (int kind = 0; kind < 2; ++kind) { // empty application data; user_canceled
    server_rig t;
    connected(t);
    const auto idle = [&] {
      return kind == 0 ? t.r.seal(content_type::application_data, {})
                       : t.r.seal(content_type::alert, bytes{std::byte{1}, std::byte{90}});
    };
    bytes in;
    for (std::size_t i = 0; i < max_idle_records; ++i) {
      const bytes r = idle();
      in.insert(in.end(), r.begin(), r.end());
    }
    (void)deliver(*t.s, t.ss, in);
    REQUIRE(!t.ss.failed);
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::application_data, bytes{std::byte{1}}));
    in.clear();
    for (std::size_t i = 0; i < max_idle_records; ++i) {
      const bytes r = idle();
      in.insert(in.end(), r.begin(), r.end());
    }
    (void)deliver(*t.s, t.ss, in);
    REQUIRE(!t.ss.failed); // data started the count again
    (void)deliver(*t.s, t.ss, idle());
    t.expect_fail(alert::unexpected_message);
  }
  { // change_cipher_spec inside the window, before the client's Finished
    server_rig t;
    (void)t.read_flight(t.hello(t.spec()));
    const bytes ccs = rogue::plain(content_type::change_cipher_spec, bytes{std::byte{1}});
    (void)deliver(*t.s, t.ss, repeat(ccs, max_idle_records));
    REQUIRE(!t.ss.failed);
    (void)deliver(*t.s, t.ss, ccs);
    t.expect_fail(alert::unexpected_message);
  }
}

namespace {

// A session for the client to offer: a ticket the hand-played server accepts, with the
// all-zero PSK the rogue derives from.
struct resumable {
  bytes ticket{std::byte{0xaa}, std::byte{0xbb}, std::byte{0xcc}};
  session s;
  bytes psk = bytes(32, std::byte{0});
  explicit resumable(std::uint64_t now_ms) {
    s.suite = aes_128_gcm_sha256::code;
    s.psk_size = 32;
    s.ticket = ticket;
    s.lifetime = 60;
    s.received_ms = now_ms;
    const auto binding = detail::session_binding<crypto::sha256>("server.test", {});
    std::memcpy(s.name_binding.data(), binding.data(), 32);
  }
  resumable(const resumable&) = delete;
};

// The client offers `r`; the hand-played server accepts it (psk_dhe_ke) with `suite`.
template <class Rig>
void resume_hello(Rig& t, resumable& r, std::uint16_t suite = aes_128_gcm_sha256::code) {
  t.cfg.resume = &r.s;
  t.start();
  REQUIRE(t.ch.extensions.find(ext::pre_shared_key) != nullptr);
  auto s = t.sh_spec();
  s.suite = suite;
  s.extra.push_back(ext_bytes([](writer& w) { write_pre_shared_key_server(w, 0); }));
  (void)t.hello(s, suite == aes_128_gcm_sha256::code, r.psk);
}

} // namespace

TEST_CASE("client: the hand-played server resumes a session (the resumed rig's control)") {
  client_rig t;
  resumable r(t.clock.ms);
  resume_hello(t, r);
  REQUIRE(!t.cs.failed);
  const bytes e = t.ee();
  t.r.hash(e);
  const bytes fin = t.r.finished();
  t.r.hash(fin);
  bytes content = e;
  content.insert(content.end(), fin.begin(), fin.end());
  (void)t.send(t.r.seal(content_type::handshake, content));
  CHECK(!t.cs.failed);
  CHECK(t.cs.done);
  CHECK(t.c->resumed());
}

TEST_CASE("client: a Certificate in a resumed handshake is unexpected_message (survey 82)") {
  client_rig t;
  resumable r(t.clock.ms);
  resume_hello(t, r);
  REQUIRE(!t.cs.failed);
  (void)t.send(t.seal_all({t.ee(), t.certificate()}));
  t.expect_fail(alert::unexpected_message);
}

TEST_CASE("client: a CertificateRequest in a resumed handshake is unexpected_message (survey "
          "83)") {
  client_rig t;
  resumable r(t.clock.ms);
  resume_hello(t, r);
  REQUIRE(!t.cs.failed);
  const std::uint16_t schemes[] = {scheme_code::ecdsa_secp256r1_sha256};
  const bytes cr = message(handshake_type::certificate_request, [&](writer& w) {
    w.u8(0);
    const auto e = w.open(2);
    write_signature_algorithms(w, ext::signature_algorithms, schemes);
    w.close(e, 2, 0xffff);
  });
  (void)t.send(t.seal_all({t.ee(), cr}));
  t.expect_fail(alert::unexpected_message);
}

TEST_CASE("client: a ServerHello accepting the PSK with a suite of another hash is "
          "illegal_parameter (survey 163)") {
  using cp2 = provider<suite_list<aes_128_gcm_sha256, aes_256_gcm_sha384>, group_list<x25519>,
                       default_schemes>;
  client_rig_t<cp2> t;
  resumable r(t.clock.ms);
  resume_hello(t, r, aes_256_gcm_sha384::code); // the session's PSK is SHA-256's
  t.expect_fail(alert::illegal_parameter);
  CHECK(!t.c->resumed());
}

TEST_CASE("client: an acknowledgement of server_name when none was sent (an IP literal) is "
          "unsupported_extension (survey 107)") {
  client_rig t;
  t.cfg.server_name = "192.0.2.1";
  t.start();
  REQUIRE(t.ch.extensions.find(ext::server_name) == nullptr);
  (void)t.hello();
  (void)t.send(t.seal_all({t.ee({raw_ext(ext::server_name, {})})}));
  t.expect_fail(alert::unsupported_extension);
  // With a name sent, the same acknowledgement is accepted.
  client_rig u;
  u.start();
  REQUIRE(u.ch.extensions.find(ext::server_name) != nullptr);
  (void)u.hello();
  (void)u.send(u.seal_all({u.ee({raw_ext(ext::server_name, {})})}));
  CHECK(!u.cs.failed);
}

TEST_CASE("client: a HelloRetryRequest cookie near 2^16 bytes is echoed across records, or "
          "refused cleanly (survey 45)") {
  // The HelloRetryRequest and the second ClientHello each span several records.
  const auto retry = [](client_rig& t, std::size_t cookie_size) {
    t.start();
    auto s = t.sh_spec();
    s.hrr = true;
    const bytes cookie(cookie_size, std::byte{0xc0});
    s.extra.push_back(ext_bytes([&](writer& w) { write_cookie(w, cookie); }));
    const bytes hrr = server_hello_message(s, t.ch.legacy_session_id);
    REQUIRE(hrr.size() > 3 * max_plaintext);
    return deliver(*t.c, t.cs, rogue::plain_split(content_type::handshake, hrr), 3 * out_size);
  };
  constexpr std::size_t echoed = 65000;
  { // Storage for the retry and room for the reply: the cookie comes back whole.
    client_rig t;
    t.store = bytes(70000);
    const bytes out = retry(t, echoed);
    REQUIRE(!t.cs.failed);
    std::size_t records = 0;
    for (std::size_t at = 0; at < out.size(); ++records) {
      auto f = frame_record(std::span(out).subspan(at));
      REQUIRE(f.has_value());
      CHECK(f->size - record_header_size <= max_plaintext);
      at += f->size;
    }
    CHECK(records >= 4u);
    const auto msgs = t.r.read(out);
    REQUIRE(msgs.size() == 1);
    client_hello ch2;
    REQUIRE(parse_client_hello(std::span(msgs[0]).subspan(4), ch2).has_value());
    const extension* c = ch2.extensions.find(ext::cookie);
    REQUIRE(c != nullptr);
    auto got = parse_cookie(c->data);
    REQUIRE(got.has_value());
    CHECK_EQ(got->size(), echoed);
  }
  { // The default 16 KiB storage: a message larger than it is illegal_parameter (0047).
    client_rig t;
    const bytes out = retry(t, echoed);
    t.expect_fail(alert::illegal_parameter);
    CHECK(wrote_plain_alert(out, alert::illegal_parameter));
  }
  { // The largest cookie a HelloRetryRequest holds does not fit a ClientHello's extensions
    // (2^16 - 1 bytes with the others): the client cannot echo it and fails cleanly.
    client_rig t;
    t.store = bytes(70000);
    const bytes out = retry(t, 0xffff - 6 - 4 - 2);
    t.expect_fail(alert::internal_error);
    CHECK(wrote_plain_alert(out, alert::internal_error));
  }
}

// RFC 8446 6.1: close_notify says the sender sends nothing more, so a handshake it
// interrupts never completes. The endpoint reports peer_closed (not failed: the alert is
// not an error, and our side may still send its own close_notify); connected() stays
// false and later records are ignored. The handshake's caller treats it as the end of the
// handshake: tls::stream's handshake() returns connection_reset (tls_stream_test).
TEST_CASE("client and server: close_notify during the handshake ends it without completing "
          "(survey 145)") {
  const bytes close_notify{std::byte{1}, std::byte{0}};
  { // Before the ServerHello (plaintext).
    client_rig t;
    t.start();
    (void)t.send(rogue::plain(content_type::alert, close_notify));
    CHECK(t.cs.saw(event::peer_closed));
    CHECK(!t.cs.failed);
    (void)t.hello();
    CHECK(!t.cs.done);
    CHECK(!t.c->connected());
  }
  { // After the ServerHello, under the handshake keys; the rest of the flight is ignored.
    client_rig t;
    t.start();
    (void)t.hello();
    (void)t.send(t.r.seal(content_type::alert, close_notify));
    CHECK(t.cs.saw(event::peer_closed));
    CHECK(!t.cs.failed);
    const bytes out = t.send(t.full_flight());
    CHECK(out.empty());
    CHECK(!t.cs.done);
    CHECK(!t.c->connected());
  }
  { // The server, before the client's Finished.
    server_rig t;
    (void)t.read_flight(t.hello(t.spec()));
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::alert, close_notify));
    CHECK(t.ss.saw(event::peer_closed));
    CHECK(!t.ss.failed);
    (void)deliver(*t.s, t.ss, t.r.seal(content_type::handshake, t.r.finished()));
    CHECK(!t.ss.done);
    CHECK(!t.s->connected());
  }
}
