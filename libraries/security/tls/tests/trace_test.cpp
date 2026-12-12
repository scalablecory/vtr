// RFC 8448's traces as end-to-end vectors for the state machines: the client and the
// server are driven with each trace's randoms and key shares, fed the peer's records from
// the trace, and what they write is compared with the trace byte for byte.
//
// What cannot be reproduced, and how the tests handle it:
// - The traces' ClientHellos and EncryptedExtensions carry extensions vtr does not
//   implement (record_size_limit, renegotiation_info, session_ticket, padding, FFDHE
//   groups) and the HelloRetryRequest a cookie. The provider's test hook
//   (connection.hpp, rewrite_outgoing) replaces those messages with the trace's before
//   they are hashed and sent; the tests first compare the fields vtr writes with the
//   trace's, and everything after (Certificate, the server's Finished, the records, the
//   client's Finished) is the state machine's own.
// - The server signs with RSA-PSS (randomized; crypto signs no RSA) and the trace's key is
//   1024-bit RSA (crypto verifies 2048 to 4096): the server signs through a canned signer
//   that returns the trace's signature after checking what it was asked to sign, and the
//   client verifies it through an OpenSSL-backed scheme (decision 0045: OpenSSL in tests
//   only); without libcrypto the client cases are skips.
// - The resumed trace accepts 0-RTT, which vtr refuses (decision 0045): the server's
//   flight is compared, then its rejection of the early data is checked; the client's
//   hello and binder are compared and checked, then its refusal of a server that accepts
//   early data it never sent.
#include "harness.hpp"
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/server.hpp>

#if VTR_TLS_HAVE_OPENSSL
extern "C" {
struct evp_pkey_st;
struct evp_md_ctx_st;
struct evp_pkey_ctx_st;
struct evp_md_st;
evp_pkey_st* d2i_PUBKEY(evp_pkey_st** a, const unsigned char** pp, long length);
void EVP_PKEY_free(evp_pkey_st* pkey);
evp_md_ctx_st* EVP_MD_CTX_new();
void EVP_MD_CTX_free(evp_md_ctx_st* ctx);
const evp_md_st* EVP_sha256();
int EVP_DigestVerifyInit(evp_md_ctx_st* ctx, evp_pkey_ctx_st** pctx, const evp_md_st* type,
                         void* engine, evp_pkey_st* pkey);
int EVP_DigestVerify(evp_md_ctx_st* ctx, const unsigned char* sig, std::size_t siglen,
                     const unsigned char* tbs, std::size_t tbslen);
int EVP_PKEY_CTX_set_rsa_padding(evp_pkey_ctx_st* ctx, int pad_mode);
int EVP_PKEY_CTX_set_rsa_pss_saltlen(evp_pkey_ctx_st* ctx, int saltlen);
int EVP_PKEY_CTX_set_rsa_mgf1_md(evp_pkey_ctx_st* ctx, const evp_md_st* md);
}
#endif

using namespace vtr;
using namespace vtr::tls;
using namespace vtr::tls::testing;

namespace {

using vstep = vtr::tls::testing::step;

const std::vector<vstep>& trace() {
  static const auto v = read_steps("rfc8448.txt");
  return v;
}

const vstep* find_step(const std::string& section, const std::string& text, int nth = 0) {
  for (const auto& s : trace())
    if (s.section == section && s.text == text && nth-- == 0)
      return &s;
  return nullptr;
}
bytes field(const std::string& section, const std::string& text, const std::string& key,
            int nth = 0) {
  const vstep* s = find_step(section, text, nth);
  REQUIRE(s != nullptr);
  REQUIRE(s->has(key));
  return hex((*s)[key]);
}
bytes rec(const std::string& section, const std::string& text, int nth = 0) {
  return field(section, text, "complete record", nth);
}
bytes cat(bytes a, const bytes& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}
std::string hx(std::span<const std::byte> b) { return to_hex(b); }

// The randoms and the ticket's age mask the state machines draw, in order.
struct scripted {
  std::deque<bytes> q;
  bool generate(std::span<std::byte> out) {
    if (q.empty() || q.front().size() != out.size())
      return false;
    std::memcpy(out.data(), q.front().data(), out.size());
    q.pop_front();
    return true;
  }
};

// A group whose "ephemeral" key is the trace's.
template <std::uint16_t Code, class K, int Slot>
struct fixed_group {
  static constexpr std::uint16_t code = Code;
  using share = K;
  static inline bytes key;
  template <class R>
  static std::expected<K, crypto::error> generate(R&) noexcept {
    if constexpr (std::is_same_v<K, crypto::x25519>)
      return K::from_private(std::span<const std::byte, 32>(key.data(), 32));
    else
      return K::from_private(
          std::span<const std::byte, K::private_key_size>(key.data(), K::private_key_size));
  }
};
using client_x25519 = fixed_group<group_code::x25519, crypto::x25519, 0>;
using server_x25519 = fixed_group<group_code::x25519, crypto::x25519, 1>;
using client_p256 = fixed_group<group_code::secp256r1, crypto::ecdh_p256, 0>;
using server_p256 = fixed_group<group_code::secp256r1, crypto::ecdh_p256, 1>;

#if VTR_TLS_HAVE_OPENSSL
constexpr bool have_openssl = true;
bool openssl_pss_sha256(x509_bytes spki, x509_bytes m, x509_bytes sig) {
  const auto* p = reinterpret_cast<const unsigned char*>(spki.data());
  evp_pkey_st* pkey = d2i_PUBKEY(nullptr, &p, static_cast<long>(spki.size()));
  if (pkey == nullptr)
    return false;
  evp_md_ctx_st* ctx = EVP_MD_CTX_new();
  evp_pkey_ctx_st* pctx = nullptr;
  bool ok = EVP_DigestVerifyInit(ctx, &pctx, EVP_sha256(), nullptr, pkey) == 1 &&
            EVP_PKEY_CTX_set_rsa_padding(pctx, 6) == 1 &&      // RSA_PKCS1_PSS_PADDING
            EVP_PKEY_CTX_set_rsa_pss_saltlen(pctx, -1) == 1 && // the digest's length
            EVP_PKEY_CTX_set_rsa_mgf1_md(pctx, EVP_sha256()) == 1 &&
            EVP_DigestVerify(ctx, reinterpret_cast<const unsigned char*>(sig.data()), sig.size(),
                             reinterpret_cast<const unsigned char*>(m.data()), m.size()) == 1;
  EVP_MD_CTX_free(ctx);
  EVP_PKEY_free(pkey);
  return ok;
}
#else
constexpr bool have_openssl = false;
bool openssl_pss_sha256(x509_bytes, x509_bytes, x509_bytes) { return false; }
#endif

// rsa_pss_rsae_sha256 for the trace's 1024-bit key, by OpenSSL.
struct openssl_pss {
  static constexpr std::uint16_t code = scheme_code::rsa_pss_rsae_sha256;
  static constexpr bool certificate_verify = true;
  static constexpr std::size_t max_spki = 600;
  static inline int calls = 0;
  static bool verify(const x509::public_key_view& k, x509_bytes m, x509_bytes s) noexcept {
    ++calls;
    return openssl_pss_sha256(k.spki, m, s);
  }
  static constexpr bool covers(x509::signature_algorithm, x509::key_algorithm) noexcept {
    return false;
  }
  static bool verify_certificate(x509::signature_algorithm, const x509::public_key_view&,
                                 x509_bytes, x509_bytes) noexcept {
    return false;
  }
};

// The test hook: messages to substitute, by type, and what the state machines wrote.
struct hooks {
  static inline std::map<handshake_type, std::deque<bytes>> replace;
  static inline std::vector<std::pair<handshake_type, bytes>> produced;
  static inline bytes keep;
  static void reset() {
    replace.clear();
    produced.clear();
  }
  static bytes first(handshake_type t, int nth = 0) {
    for (const auto& [type, b] : produced)
      if (type == t && nth-- == 0)
        return b;
    return {};
  }
};

template <class Suites, class Groups, class Schemes>
struct trace_provider : provider<Suites, Groups, Schemes, scripted> {
  static std::span<const std::byte> rewrite_outgoing(handshake_type t,
                                                     std::span<const std::byte> m) {
    hooks::produced.emplace_back(t, bytes(m.begin(), m.end()));
    auto it = hooks::replace.find(t);
    if (it == hooks::replace.end() || it->second.empty())
      return m;
    hooks::keep = it->second.front();
    it->second.pop_front();
    return hooks::keep;
  }
};

using trace_suites = suite_list<aes_128_gcm_sha256, chacha20_poly1305_sha256, aes_256_gcm_sha384>;

// Signs by returning the trace's signature; keeps what it was asked to sign.
struct canned_signer {
  static constexpr std::uint16_t tls_scheme = scheme_code::rsa_pss_rsae_sha256;
  bytes signature;
  mutable bytes content;
  std::expected<bytes, crypto::error> sign(scripted&, std::span<const std::byte> m) const {
    content.assign(m.begin(), m.end());
    return signature;
  }
};

// Seals every ticket as `ticket`, and opens only `ticket`, to the last state sealed (or
// the one a test sets).
struct capture_sealer {
  bytes ticket;
  bytes plaintext;
  std::size_t seal(std::span<const std::byte> pt, std::span<std::byte> out) {
    plaintext.assign(pt.begin(), pt.end());
    std::memcpy(out.data(), ticket.data(), ticket.size());
    return ticket.size();
  }
  std::size_t open(std::span<const std::byte> t, std::span<std::byte> out) {
    if (plaintext.empty() || t.size() != ticket.size() ||
        std::memcmp(t.data(), ticket.data(), t.size()) != 0)
      return 0;
    std::memcpy(out.data(), plaintext.data(), plaintext.size());
    return plaintext.size();
  }
};

// Accepts only the trace's certificate, for the name "server".
struct pinned {
  static constexpr std::size_t max_chain = 4;
  bytes der;
  int calls = 0;
  result<x509::public_key_view> authenticate(certificate_chain chain, std::string_view host,
                                             std::int64_t) {
    ++calls;
    if (chain.size() != 1 || host != "server" || chain[0].size() != der.size() ||
        std::memcmp(chain[0].data(), der.data(), der.size()) != 0)
      return std::unexpected(alert::bad_certificate);
    auto c = x509::parse(chain[0]);
    if (!c)
      return std::unexpected(alert::bad_certificate);
    return c->key;
  }
};

bytes trace_certificate(const std::string& section) {
  const bytes msg =
      field(section, "server construct a Certificate handshake message", "Certificate");
  auto c = parse_certificate(std::span(msg).subspan(4));
  REQUIRE(c.has_value());
  auto it = c->entries();
  const auto e = it.next();
  REQUIRE(e.has_value());
  return bytes(e->cert_data.begin(), e->cert_data.end());
}
bytes trace_signature(const std::string& section) {
  const bytes msg =
      field(section, "server construct a CertificateVerify handshake message", "CertificateVerify");
  auto cv = parse_certificate_verify(std::span(msg).subspan(4));
  REQUIRE(cv.has_value());
  return bytes(cv->signature.begin(), cv->signature.end());
}
bytes server_random(const std::string& section, int nth = 0) {
  const bytes sh =
      field(section, "server construct a ServerHello handshake message", "ServerHello", nth);
  return bytes(sh.begin() + 6, sh.begin() + 38);
}
bytes client_random(const std::string& section) {
  const bytes ch =
      field(section, "client construct a ClientHello handshake message", "ClientHello");
  return bytes(ch.begin() + 6, ch.begin() + 38);
}

// The ClientHello fields vtr writes agree with the trace's: the version, random, session
// ID, suites, compression, and the extensions named.
void check_hello_fields(const bytes& ours_msg, const bytes& theirs_msg,
                        std::initializer_list<std::uint16_t> same) {
  client_hello ours, theirs;
  REQUIRE(parse_client_hello(std::span(ours_msg).subspan(4), ours).has_value());
  REQUIRE(parse_client_hello(std::span(theirs_msg).subspan(4), theirs).has_value());
  CHECK_EQ(ours.legacy_version, theirs.legacy_version);
  CHECK_EQ(hx(ours.random), hx(theirs.random));
  CHECK_EQ(hx(ours.legacy_session_id), hx(theirs.legacy_session_id));
  CHECK_EQ(hx(ours.cipher_suites.bytes), hx(theirs.cipher_suites.bytes));
  CHECK_EQ(hx(ours.legacy_compression_methods), hx(theirs.legacy_compression_methods));
  for (const std::uint16_t type : same) {
    const extension* a = ours.extensions.find(type);
    const extension* b = theirs.extensions.find(type);
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    CHECK_EQ(hx(a->data), hx(b->data));
  }
  // What vtr writes beyond the trace's ClientHello: nothing.
  for (const auto& e : ours.extensions.all())
    CHECK(theirs.extensions.find(e.type) != nullptr);
}

// --- Server side ---------------------------------------------------------------------

struct trace_server {
  using sp = trace_provider<trace_suites, group_list<server_x25519>, default_schemes>;
  std::string section;
  fixed_clock clock;
  scripted rnd;
  canned_signer key;
  bytes der;
  std::vector<std::span<const std::byte>> chain;
  capture_sealer sealer;
  std::string_view names[1] = {"server"};
  bytes store = bytes(4096);
  std::optional<server<sp, canned_signer>> s;
  side ss;

  explicit trace_server(std::string sec, int sh_nth = 0) : section(std::move(sec)) {
    hooks::reset();
    server_x25519::key =
        field(section, "server create an ephemeral x25519 key pair", "private key");
    rnd.q.push_back(server_random(section, sh_nth));
    der = trace_certificate("simple");
    chain = {der};
    key.signature = section == "resumed" ? bytes{} : trace_signature(section);
    hooks::replace[handshake_type::encrypted_extensions].push_back(
        field(section, "server construct an EncryptedExtensions handshake message",
              "EncryptedExtensions"));
  }
  void make(std::uint32_t lifetime = 30) {
    server_config<sp, canned_signer> cfg{.random = rnd,
                                         .clock = clock_ref(clock),
                                         .certificates = chain,
                                         .key = key,
                                         .server_names = names,
                                         .tickets = ticket_ref(sealer),
                                         .ticket_lifetime = lifetime};
    s.emplace(cfg, store);
  }
};

} // namespace

TEST_CASE("rfc8448 simple: the server's flight, ticket and records byte for byte") {
  trace_server t("simple");
  const bytes nst_msg =
      field("simple", "server construct a NewSessionTicket handshake message", "NewSessionTicket");
  new_session_ticket nst;
  REQUIRE(parse_new_session_ticket(std::span(nst_msg).subspan(4), nst).has_value());
  t.sealer.ticket.assign(nst.ticket.begin(), nst.ticket.end());
  bytes age(4);
  crypto::store_be32(age.data(), nst.ticket_age_add);
  t.rnd.q.push_back(age);
  t.make();
  auto& s = *t.s;

  const bytes flight = deliver(s, t.ss, rec("simple", "client send handshake record", 0));
  CHECK_EQ(hx(flight), hx(cat(rec("simple", "server send handshake record", 0),
                              rec("simple", "server send handshake record", 1))));
  // The ServerHello, Certificate and Finished are ours, unreplaced.
  CHECK_EQ(hx(hooks::first(handshake_type::server_hello)),
           hx(field("simple", "server construct a ServerHello handshake message", "ServerHello")));
  CHECK_EQ(hx(hooks::first(handshake_type::certificate)),
           hx(field("simple", "server construct a Certificate handshake message", "Certificate")));
  CHECK_EQ(hx(hooks::first(handshake_type::finished)),
           hx(field("simple", "server construct a Finished handshake message", "Finished")));
  // Our EncryptedExtensions (replaced by the trace's): the server_name acknowledgement.
  CHECK_EQ(hx(hooks::first(handshake_type::encrypted_extensions)), "08000006000400000000");
  // What the server signed: 64 spaces, the context, 0, Hash(ClientHello..Certificate).
  REQUIRE(t.key.content.size() == 64 + 33 + 1 + 32);
  CHECK_EQ(std::string(reinterpret_cast<const char*>(t.key.content.data()) + 64, 33),
           "TLS 1.3, server CertificateVerify");

  const bytes after = deliver(s, t.ss, rec("simple", "client send handshake record", 1));
  CHECK(t.ss.done);
  CHECK(!after.empty()); // the NewSessionTicket record
  new_session_ticket ours;
  const bytes ours_msg = hooks::first(handshake_type::new_session_ticket);
  REQUIRE(parse_new_session_ticket(std::span(ours_msg).subspan(4), ours).has_value());
  CHECK_EQ(ours.ticket_lifetime, nst.ticket_lifetime);
  CHECK_EQ(ours.ticket_age_add, nst.ticket_age_add);
  CHECK_EQ(hx(ours.ticket_nonce), hx(nst.ticket_nonce));
  CHECK_EQ(hx(ours.ticket), hx(nst.ticket));
  CHECK_EQ(ours.extensions.count, 0u); // no early_data: 0-RTT is not offered
  // The ticket seals the PSK of 4.6.1.
  auto state = decode_ticket_state(t.sealer.plaintext);
  REQUIRE(state.has_value());
  CHECK_EQ(state->suite, aes_128_gcm_sha256::code);
  CHECK_EQ(state->lifetime, 30u);
  CHECK_EQ(
      hx(state->psk.view().first(state->psk_size)),
      hx(field("simple", "server generate resumption secret \"tls13 resumption\"", "expanded")));

  const bytes payload = field("simple", "client send application_data record", "payload");
  (void)deliver(s, t.ss, rec("simple", "client send application_data record"));
  CHECK_EQ(hx(t.ss.app), hx(payload));
  bytes out(out_size);
  const bytes spayload = field("simple", "server send application_data record", "payload");
  auto w = s.write(spayload, out);
  REQUIRE(w.has_value());
  CHECK_EQ(hx(std::span(out).first(w->written)),
           hx(rec("simple", "server send application_data record")));
  (void)deliver(s, t.ss, rec("simple", "client send alert record"));
  CHECK(t.ss.saw(event::peer_closed));
  auto c = s.close(out);
  REQUIRE(c.has_value());
  CHECK_EQ(hx(std::span(out).first(*c)), hx(rec("simple", "server send alert record")));
}

TEST_CASE("rfc8448 hrr: the server's HelloRetryRequest, flight and alert byte for byte") {
  using sp = trace_provider<trace_suites, group_list<server_p256>, default_schemes>;
  hooks::reset();
  server_p256::key = field("hrr", "server create an ephemeral P-256 key pair", "private key");
  fixed_clock clock;
  scripted rnd;
  rnd.q.push_back(server_random("hrr", 1));
  canned_signer key{trace_signature("hrr"), {}};
  const bytes der = trace_certificate("hrr");
  std::vector<std::span<const std::byte>> chain{der};
  std::string_view names[] = {"server"};
  const bytes hrr =
      field("hrr", "server construct a ServerHello handshake message", "ServerHello", 0);
  hooks::replace[handshake_type::server_hello].push_back(hrr); // it carries a cookie
  hooks::replace[handshake_type::encrypted_extensions].push_back(field(
      "hrr", "server construct an EncryptedExtensions handshake message", "EncryptedExtensions"));
  server_config<sp, canned_signer> cfg{.random = rnd,
                                       .clock = clock_ref(clock),
                                       .certificates = chain,
                                       .key = key,
                                       .server_names = names};
  bytes store(4096);
  server<sp, canned_signer> s(cfg, store);
  side ss;
  const bytes out1 = deliver(s, ss, rec("hrr", "client send handshake record", 0));
  CHECK_EQ(hx(out1), hx(rec("hrr", "server send handshake record", 0)));
  // Our HelloRetryRequest: the trace's without its cookie.
  server_hello ours;
  const bytes ours_msg = hooks::first(handshake_type::server_hello);
  REQUIRE(parse_server_hello(std::span(ours_msg).subspan(4), ours).has_value());
  CHECK(ours.hello_retry_request);
  CHECK_EQ(ours.cipher_suite, aes_128_gcm_sha256::code);
  REQUIRE(ours.extensions.find(ext::key_share) != nullptr);
  CHECK_EQ(*parse_key_share_hrr(ours.extensions.find(ext::key_share)->data), group_code::secp256r1);
  CHECK(ours.extensions.find(ext::cookie) == nullptr);
  CHECK(s.hello_retried());

  const bytes out2 = deliver(s, ss, rec("hrr", "client send handshake record", 1));
  CHECK_EQ(hx(out2), hx(cat(rec("hrr", "server send handshake record", 1),
                            rec("hrr", "server send handshake record", 2))));
  (void)deliver(s, ss, rec("hrr", "client send handshake record", 2));
  CHECK(ss.done);
  CHECK(s.connected());
  (void)deliver(s, ss, rec("hrr", "client send alert record"));
  CHECK(ss.saw(event::peer_closed));
  bytes out(out_size);
  auto c = s.close(out);
  REQUIRE(c.has_value());
  CHECK_EQ(hx(std::span(out).first(*c)), hx(rec("hrr", "server send alert record")));
}

TEST_CASE("rfc8448 compat: the server's change_cipher_spec after its ServerHello") {
  trace_server t("compat");
  t.make();
  auto& s = *t.s;
  const bytes flight = deliver(s, t.ss, rec("compat", "client send handshake record", 0));
  CHECK_EQ(hx(flight), hx(cat(cat(rec("compat", "server send handshake record", 0),
                                  rec("compat", "server send change_cipher_spec record")),
                              rec("compat", "server send handshake record", 1))));
  // The client's change_cipher_spec is dropped, its Finished accepted.
  (void)deliver(s, t.ss,
                cat(rec("compat", "client send change_cipher_spec record"),
                    rec("compat", "client send handshake record", 1)));
  CHECK(t.ss.done);
  CHECK_EQ(s.stats().records_dropped, 1u);
  (void)deliver(s, t.ss, rec("compat", "client send alert record"));
  bytes out(out_size);
  auto c = s.close(out);
  REQUIRE(c.has_value());
  CHECK_EQ(hx(std::span(out).first(*c)), hx(rec("compat", "server send alert record")));
}

TEST_CASE("rfc8448 resumed: the server resumes from the trace's ticket, then rejects 0-RTT") {
  trace_server t("resumed");
  const bytes nst_msg =
      field("simple", "server construct a NewSessionTicket handshake message", "NewSessionTicket");
  new_session_ticket nst;
  REQUIRE(parse_new_session_ticket(std::span(nst_msg).subspan(4), nst).has_value());
  t.sealer.ticket.assign(nst.ticket.begin(), nst.ticket.end());
  ticket_state state;
  state.suite = aes_128_gcm_sha256::code;
  state.issued_ms = t.clock.ms - 2000;
  state.lifetime = 30;
  state.age_add = nst.ticket_age_add;
  const bytes psk =
      field("simple", "server generate resumption secret \"tls13 resumption\"", "expanded");
  std::memcpy(state.psk.data().data(), psk.data(), 32);
  state.psk_size = 32;
  // Issued under the trace's server name, no ALPN (as the resumed hello asks).
  const auto binding = detail::session_binding<crypto::sha256>("server", {});
  std::memcpy(state.binding.data(), binding.data(), 32);
  t.sealer.plaintext.resize(max_ticket_state);
  t.sealer.plaintext.resize(encode_ticket_state(state, t.sealer.plaintext));
  t.make();
  auto& s = *t.s;
  const bytes flight = deliver(s, t.ss, rec("resumed", "client send handshake record", 0));
  CHECK(s.resumed());
  CHECK_EQ(hx(flight), hx(cat(rec("resumed", "server send handshake record", 0),
                              rec("resumed", "server send handshake record", 1))));
  CHECK_EQ(hx(hooks::first(handshake_type::server_hello)),
           hx(field("resumed", "server construct a ServerHello handshake message", "ServerHello")));
  CHECK_EQ(hx(hooks::first(handshake_type::finished)),
           hx(field("resumed", "server construct a Finished handshake message", "Finished")));
  // 0-RTT refused: the early data and EndOfEarlyData (under the early key) are skipped.
  (void)deliver(s, t.ss, rec("resumed", "client send application_data record", 0));
  (void)deliver(s, t.ss, rec("resumed", "client send handshake record", 1));
  CHECK_EQ(s.stats().records_dropped, 2u);
  CHECK(!t.ss.failed);
  // The trace's client Finished covers the EndOfEarlyData this server never accepted.
  (void)deliver(s, t.ss, rec("resumed", "client send handshake record", 2));
  CHECK(t.ss.failed);
  CHECK(t.ss.error == alert::decrypt_error);
}

TEST_CASE("rfc8448 resumed: a ticket that does not open falls back to a full handshake") {
  trace_server t("resumed");
  t.sealer.ticket = bytes(178, std::byte{1}); // not the client's ticket
  t.sealer.plaintext = bytes(10, std::byte{1});
  t.make();
  auto& s = *t.s;
  (void)deliver(s, t.ss, rec("resumed", "client send handshake record", 0));
  // The trace's resumed hello has no signature_algorithms problem: it falls back to a
  // certificate handshake (the canned signer has no signature, so it signs nothing).
  CHECK(!s.resumed());
  CHECK_EQ(s.server_counters().psk_refused, 1u);
}

// --- Client side -----------------------------------------------------------------------

namespace {

struct trace_client {
  using cp = trace_provider<trace_suites, group_list<client_x25519, client_p256>,
                            scheme_list<openssl_pss>>;
  std::string section;
  fixed_clock clock;
  scripted rnd;
  pinned auth;
  bytes store = bytes(16384);
  session resume;
  std::optional<client<cp, pinned>> c;
  side cs;

  explicit trace_client(std::string sec) : section(std::move(sec)) {
    hooks::reset();
    client_x25519::key =
        field(section, "client create an ephemeral x25519 key pair", "private key");
    if (section == "hrr")
      client_p256::key = field("hrr", "client create an ephemeral P-256 key pair", "private key");
    rnd.q.push_back(client_random(section));
    auth.der = trace_certificate("simple");
    // The record's payload: the resumed trace's "ClientHello" lacks the binders.
    hooks::replace[handshake_type::client_hello].push_back(
        field(section, "client send handshake record", "payload"));
  }
  void make(bool compat = false, const session* r = nullptr) {
    client_config<cp, pinned> cfg{.random = rnd,
                                  .clock = clock_ref(clock),
                                  .authenticator = auth,
                                  .server_name = "server",
                                  .resume = r,
                                  .middlebox_compat = compat};
    c.emplace(cfg, store);
  }
  bytes start() {
    bytes out(out_size);
    auto n = c->start(out);
    REQUIRE(n.has_value());
    return bytes(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(*n));
  }
};

} // namespace

TEST_CASE("rfc8448 simple: the client's hello, Finished, ticket and records byte for byte") {
  if (!have_openssl)
    SKIP("libcrypto is not available to verify the trace's 1024-bit RSA-PSS signature");
  trace_client t("simple");
  t.make();
  auto& c = *t.c;
  CHECK_EQ(hx(t.start()), hx(rec("simple", "client send handshake record", 0)));
  const bytes trace_ch =
      field("simple", "client construct a ClientHello handshake message", "ClientHello");
  check_hello_fields(
      hooks::first(handshake_type::client_hello), trace_ch,
      {ext::server_name, ext::key_share, ext::supported_versions, ext::psk_key_exchange_modes});

  openssl_pss::calls = 0;
  const bytes fin = deliver(c, t.cs,
                            cat(rec("simple", "server send handshake record", 0),
                                rec("simple", "server send handshake record", 1)));
  CHECK(t.cs.done);
  CHECK_EQ(hx(fin), hx(rec("simple", "client send handshake record", 1)));
  CHECK_EQ(c.signature_scheme(), scheme_code::rsa_pss_rsae_sha256);
  CHECK_EQ(openssl_pss::calls, 1);
  CHECK_EQ(t.auth.calls, 1);

  (void)deliver(c, t.cs, rec("simple", "server send handshake record", 2));
  REQUIRE(t.cs.saw(event::ticket));
  const session& s = c.ticket();
  CHECK_EQ(
      hx(s.psk.view().first(s.psk_size)),
      hx(field("simple", "server generate resumption secret \"tls13 resumption\"", "expanded")));
  CHECK_EQ(s.lifetime, 30u);
  CHECK_EQ(s.suite, aes_128_gcm_sha256::code);

  bytes out(out_size);
  const bytes payload = field("simple", "client send application_data record", "payload");
  auto w = c.write(payload, out);
  REQUIRE(w.has_value());
  CHECK_EQ(hx(std::span(out).first(w->written)),
           hx(rec("simple", "client send application_data record")));
  (void)deliver(c, t.cs, rec("simple", "server send application_data record"));
  CHECK_EQ(hx(t.cs.app), hx(field("simple", "server send application_data record", "payload")));
  auto a = c.close(out);
  REQUIRE(a.has_value());
  CHECK_EQ(hx(std::span(out).first(*a)), hx(rec("simple", "client send alert record")));
  (void)deliver(c, t.cs, rec("simple", "server send alert record"));
  CHECK(t.cs.saw(event::peer_closed));
}

TEST_CASE("rfc8448 hrr: the client's second hello and Finished byte for byte") {
  if (!have_openssl)
    SKIP("libcrypto is not available to verify the trace's 1024-bit RSA-PSS signature");
  trace_client t("hrr");
  const bytes ch2 =
      field("hrr", "client construct a ClientHello handshake message", "ClientHello", 1);
  hooks::replace[handshake_type::client_hello].push_back(ch2);
  t.make();
  auto& c = *t.c;
  CHECK_EQ(hx(t.start()), hx(rec("hrr", "client send handshake record", 0)));
  const bytes out2 = deliver(c, t.cs, rec("hrr", "server send handshake record", 0));
  CHECK_EQ(hx(out2), hx(rec("hrr", "client send handshake record", 1)));
  // Our second hello: the P-256 share, the cookie echoed (4.2.2).
  check_hello_fields(hooks::first(handshake_type::client_hello, 1), ch2,
                     {ext::server_name, ext::key_share, ext::supported_versions, ext::cookie,
                      ext::psk_key_exchange_modes});
  CHECK(c.hello_retried());
  const bytes fin = deliver(c, t.cs,
                            cat(rec("hrr", "server send handshake record", 1),
                                rec("hrr", "server send handshake record", 2)));
  CHECK(t.cs.done);
  CHECK_EQ(c.key_share_group(), group_code::secp256r1);
  CHECK_EQ(hx(fin), hx(rec("hrr", "client send handshake record", 2)));
  bytes out(out_size);
  auto a = c.close(out);
  REQUIRE(a.has_value());
  CHECK_EQ(hx(std::span(out).first(*a)), hx(rec("hrr", "client send alert record")));
}

TEST_CASE("rfc8448 compat: the client's session ID and change_cipher_spec") {
  if (!have_openssl)
    SKIP("libcrypto is not available to verify the trace's 1024-bit RSA-PSS signature");
  trace_client t("compat");
  const bytes ch =
      field("compat", "client construct a ClientHello handshake message", "ClientHello");
  t.rnd.q.push_back(bytes(ch.begin() + 39, ch.begin() + 39 + 32)); // the session ID
  t.make(true);
  auto& c = *t.c;
  CHECK_EQ(hx(t.start()), hx(rec("compat", "client send handshake record", 0)));
  check_hello_fields(
      hooks::first(handshake_type::client_hello), ch,
      {ext::server_name, ext::key_share, ext::supported_versions, ext::psk_key_exchange_modes});
  const bytes fin = deliver(c, t.cs,
                            cat(cat(rec("compat", "server send handshake record", 0),
                                    rec("compat", "server send change_cipher_spec record")),
                                rec("compat", "server send handshake record", 1)));
  CHECK(t.cs.done);
  CHECK_EQ(hx(fin), hx(cat(rec("compat", "client send change_cipher_spec record"),
                           rec("compat", "client send handshake record", 1))));
  bytes out(out_size);
  auto a = c.close(out);
  REQUIRE(a.has_value());
  CHECK_EQ(hx(std::span(out).first(*a)), hx(rec("compat", "client send alert record")));
}

TEST_CASE("rfc8448 resumed: the client's PSK offer and binder, then its refusal of 0-RTT") {
  if (!have_openssl)
    SKIP("libcrypto is not available (the trace client's provider names the OpenSSL scheme)");
  trace_client t("resumed");
  const bytes nst_msg =
      field("simple", "server construct a NewSessionTicket handshake message", "NewSessionTicket");
  new_session_ticket nst;
  REQUIRE(parse_new_session_ticket(std::span(nst_msg).subspan(4), nst).has_value());
  const bytes ch = field("resumed", "client send handshake record", "payload");
  client_hello trace_ch;
  REQUIRE(parse_client_hello(std::span(ch).subspan(4), trace_ch).has_value());
  auto offered = parse_pre_shared_key_client(trace_ch.extensions.find(ext::pre_shared_key)->data);
  REQUIRE(offered.has_value());
  const std::uint32_t age = offered->identity(0).obfuscated_ticket_age - nst.ticket_age_add;
  const bytes psk =
      field("simple", "server generate resumption secret \"tls13 resumption\"", "expanded");
  t.resume.suite = aes_128_gcm_sha256::code;
  std::memcpy(t.resume.psk.data().data(), psk.data(), 32);
  t.resume.psk_size = 32;
  const bytes ticket(nst.ticket.begin(), nst.ticket.end());
  t.resume.ticket = ticket;
  t.resume.age_add = nst.ticket_age_add;
  t.resume.lifetime = nst.ticket_lifetime;
  t.resume.received_ms = t.clock.ms - age;
  const auto binding = detail::session_binding<crypto::sha256>("server", {});
  std::memcpy(t.resume.name_binding.data(), binding.data(), 32);
  t.make(false, &t.resume);
  auto& c = *t.c;
  CHECK_EQ(hx(t.start()), hx(rec("resumed", "client send handshake record", 0)));
  // Our hello offers the same identity and obfuscated age as the trace's.
  const bytes ours_msg = hooks::first(handshake_type::client_hello);
  client_hello ours;
  REQUIRE(parse_client_hello(std::span(ours_msg).subspan(4), ours).has_value());
  const extension* pk = ours.extensions.find(ext::pre_shared_key);
  REQUIRE(pk != nullptr);
  CHECK_EQ(ours.extensions.entries[ours.extensions.count - 1].type, ext::pre_shared_key);
  auto ours_psk = parse_pre_shared_key_client(pk->data);
  REQUIRE(ours_psk.has_value());
  REQUIRE(ours_psk->count == 1);
  CHECK_EQ(hx(ours_psk->identity(0).identity), hx(offered->identity(0).identity));
  CHECK_EQ(ours_psk->identity(0).obfuscated_ticket_age, offered->identity(0).obfuscated_ticket_age);
  CHECK(ours.extensions.find(ext::early_data) == nullptr); // no 0-RTT
  // Our binder, recomputed here from the trace's binder key over our truncated hello.
  {
    using H = crypto::sha256;
    transcript<H> tr;
    tr.update(std::span(ours_msg).first(ours_msg.size() - ours_psk->binders_wire_size()));
    const early_secret<H> early(psk);
    CHECK_EQ(hx(early.view()), hx(field("resumed", "client extract secret \"early\"", "secret")));
    const auto fk = finished_key<H>(early.binder_key(psk_kind::resumption).view());
    CHECK(check_verify_data<H>(fk.view(), tr.current(), ours_psk->binder(0)));
  }
  // The trace's server accepts early data; this client never sends any, so it refuses
  // the EncryptedExtensions it decrypted with the resumed handshake keys.
  (void)deliver(c, t.cs, rec("resumed", "server send handshake record", 0));
  CHECK(!t.cs.failed);
  (void)deliver(c, t.cs, rec("resumed", "server send handshake record", 1));
  CHECK(t.cs.failed);
  CHECK(t.cs.error == alert::unsupported_extension);
  CHECK(c.resumed());
}
