// The TLS 1.3 state machines in QUIC mode (with_quic<P>, RFC 9001): client against server
// through quic_handler, no records. Messages and their levels, the secrets of each level
// (the same on both sides), the quic_transport_parameters extension, ALPN required, no
// middlebox compatibility mode, KeyUpdate refused, handshake bytes at the wrong level,
// HelloRetryRequest and resumption; and a TCP server refusing the QUIC extension. Built
// twice: as tls_quic_option_test (VTR_TLS_QUIC_OPTION) every server is over
// with_quic_option<P> (decision 0217), QUIC's by set_quic(), and the last cases check what
// that one type does on each transport.
#include "harness.hpp"
#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/quic.hpp>
#include <vtr/tls/server.hpp>

using namespace vtr;
using namespace vtr::tls;
using namespace vtr::tls::testing;

namespace {

using p256_signer = crypto::ecdsa_p256_sha256::signer;

// The servers of this build: QUIC mode by with_quic<P>, or (tls_quic_option_test,
// VTR_TLS_QUIC_OPTION) by with_quic_option<P> and set_quic(), and over TCP P itself or
// with_quic_option<P> without set_quic() (decision 0217).
#if VTR_TLS_QUIC_OPTION
template <class P>
using quic_server = with_quic_option<P>;
template <class P>
using tcp_server = with_quic_option<P>;
#else
template <class P>
using quic_server = with_quic<P>;
template <class P>
using tcp_server = P;
#endif

struct message {
  quic_level level;
  bytes data;
};

// Records what a side gives QUIC.
struct recorder final : quic_handler {
  std::vector<message> out;
  std::map<std::pair<quic_level, bool>, std::pair<std::uint16_t, bytes>> secrets;
  std::vector<quic_level> secret_order;
  bytes peer;
  std::size_t peer_calls = 0;
  std::vector<bytes> tickets;
  bool refuse_data = false, refuse_secret = false, refuse_params = false;

  bool handshake_data(quic_level l, std::span<const std::byte> m) noexcept override {
    if (refuse_data)
      return false;
    out.push_back({l, bytes(m.begin(), m.end())});
    return true;
  }
  bool secret(quic_level l, bool write, std::uint16_t suite,
              std::span<const std::byte> s) noexcept override {
    if (refuse_secret)
      return false;
    secrets[{l, write}] = {suite, bytes(s.begin(), s.end())};
    secret_order.push_back(l);
    return true;
  }
  bool peer_parameters(std::span<const std::byte> b) noexcept override {
    ++peer_calls;
    if (refuse_params)
      return false;
    peer.assign(b.begin(), b.end());
    return true;
  }
  void ticket(std::span<const std::byte> b) noexcept override {
    tickets.emplace_back(b.begin(), b.end());
  }
};

struct failure {
  bool failed = false;
  alert error = alert::close_notify;
  bool violation = false;
};

p256_signer p256_key() {
  return *p256_signer::from_private(std::span<const std::byte, 32>(cert("key_p256").data(), 32));
}

template <class Groups = default_groups, class SGroups = Groups, class Suites = default_suites>
struct quic_duo {
  using CP = with_quic<provider<Suites, Groups, default_schemes>>;
  using SP = quic_server<provider<Suites, SGroups, default_schemes>>;
  using auth_t = x509_authenticator<typename CP::schemes>;
  fixed_clock clock;
  seeded_drbg crng{1}, srng{2};
  anchors trust{"root_p256"};
  auth_t auth{trust.list};
  p256_signer key = p256_key();
  std::vector<std::span<const std::byte>> chain{cert("leaf_p256")};
  ticket_keys<> tickets;
  std::vector<std::string_view> client_alpn{"h3"}, server_alpn{"h3"};
  bytes ctp{std::byte{1}, std::byte{2}, std::byte{3}};
  bytes stp{std::byte{4}, std::byte{5}, std::byte{6}, std::byte{7}};
  recorder cr, sr;
  bytes cstore = bytes(16384), sstore = bytes(4096), scratch = bytes(16384);
  client_config<CP, auth_t> ccfg{.random = crng.drbg,
                                 .clock = clock_ref(clock),
                                 .authenticator = auth,
                                 .server_name = "server.test"};
  server_config<SP, p256_signer> scfg{
      .random = srng.drbg, .clock = clock_ref(clock), .certificates = {}, .key = key};
  std::optional<client<CP, auth_t>> c;
  std::optional<server<SP, p256_signer>> s;
  failure cf, sf;
  // Rewrites a message in flight: (to the client?, the message).
  std::function<void(bool, message&)> tamper = [](bool, message&) {};
  // Delivers each message in pieces of this size (0: whole).
  std::size_t piece = 0;

  quic_duo() { REQUIRE(tickets.rotate(srng)); }

  void make() {
    scfg.certificates = chain;
    scfg.alpn = server_alpn;
    if (!scfg.tickets)
      scfg.tickets = ticket_ref(tickets);
    ccfg.alpn = client_alpn;
    c.emplace(ccfg, cstore);
    s.emplace(scfg, sstore);
    c->set_quic(cr, ctp);
    s->set_quic(sr, stp);
    cf = sf = failure{};
    cr.out.clear();
    sr.out.clear();
  }

  template <class E>
  void give(E& e, recorder&, failure& f, const message& m) {
    if (f.failed)
      return;
    const std::size_t step = piece == 0 ? m.data.size() : piece;
    for (std::size_t off = 0; off < m.data.size() && !f.failed; off += step) {
      const auto part = std::span(m.data).subspan(off, std::min(step, m.data.size() - off));
      if (auto r = e.provide(m.level, part, scratch); !r) {
        f.failed = true;
        f.error = r.error();
        f.violation = e.protocol_violation();
      }
    }
  }

  // Carries messages both ways until both sides are quiet.
  void pump() {
    for (int round = 0; round < 16; ++round) {
      auto to_server = std::move(cr.out);
      auto to_client = std::move(sr.out);
      cr.out.clear();
      sr.out.clear();
      if (to_server.empty() && to_client.empty())
        return;
      for (auto& m : to_server) {
        tamper(false, m);
        give(*s, sr, sf, m);
      }
      for (auto& m : to_client) {
        tamper(true, m);
        give(*c, cr, cf, m);
      }
    }
  }

  bool run() {
    make();
    if (!c->start(scratch))
      return false;
    pump();
    return c->connected() && s->connected();
  }
};

// The extensions block of a ClientHello (with_ch) or EncryptedExtensions message, with
// `drop` removed; a ClientHello may get another legacy_session_id.
bytes edit(const bytes& msg, std::uint16_t drop, const bytes* session_id = nullptr) {
  const std::span<const std::byte> body = std::span(msg).subspan(4);
  bytes head;
  std::size_t at = 0;
  if (msg[0] == std::byte{1}) { // ClientHello
    at = 34;
    const std::size_t sid = std::size_t(body[at]);
    head.assign(body.begin(), body.begin() + 34);
    const bytes old(body.begin() + 35, body.begin() + 35 + static_cast<std::ptrdiff_t>(sid));
    const bytes& use = session_id != nullptr ? *session_id : old;
    head.push_back(static_cast<std::byte>(use.size()));
    head.insert(head.end(), use.begin(), use.end());
    at += 1 + sid;
    const std::size_t suites = (std::size_t(body[at]) << 8) | std::size_t(body[at + 1]);
    const std::size_t comp = std::size_t(body[at + 2 + suites]);
    const std::size_t rest = 2 + suites + 1 + comp;
    head.insert(head.end(), body.begin() + static_cast<std::ptrdiff_t>(at),
                body.begin() + static_cast<std::ptrdiff_t>(at + rest));
    at += rest;
  }
  const std::size_t len = (std::size_t(body[at]) << 8) | std::size_t(body[at + 1]);
  bytes exts;
  for (std::size_t p = at + 2; p < at + 2 + len;) {
    const std::uint16_t type =
        static_cast<std::uint16_t>((std::size_t(body[p]) << 8) | std::size_t(body[p + 1]));
    const std::size_t n = (std::size_t(body[p + 2]) << 8) | std::size_t(body[p + 3]);
    if (type != drop)
      exts.insert(exts.end(), body.begin() + static_cast<std::ptrdiff_t>(p),
                  body.begin() + static_cast<std::ptrdiff_t>(p + 4 + n));
    p += 4 + n;
  }
  head.push_back(static_cast<std::byte>(exts.size() >> 8));
  head.push_back(static_cast<std::byte>(exts.size()));
  head.insert(head.end(), exts.begin(), exts.end());
  bytes out{msg[0], static_cast<std::byte>(head.size() >> 16),
            static_cast<std::byte>(head.size() >> 8), static_cast<std::byte>(head.size())};
  out.insert(out.end(), head.begin(), head.end());
  return out;
}

bool has_extension(const bytes& msg, std::uint16_t type) {
  return edit(msg, type).size() != msg.size();
}

} // namespace

TEST_CASE("quic: the handshake at each level, the same secrets both sides, parameters and ALPN") {
  quic_duo<> d;
  REQUIRE(d.run());
  CHECK(!d.cf.failed);
  CHECK(!d.sf.failed);
  CHECK_EQ(std::string(d.c->alpn()), "h3");
  CHECK_EQ(std::string(d.s->alpn()), "h3");
  // Each side has the other's transport parameters, once.
  CHECK(d.cr.peer == d.stp);
  CHECK(d.sr.peer == d.ctp);
  CHECK_EQ(d.cr.peer_calls, 1u);
  // Secrets: Handshake then application, each direction, the same on both sides.
  for (const auto l : {quic_level::handshake, quic_level::application}) {
    const std::pair w{l, true}, r{l, false};
    REQUIRE(d.cr.secrets.count(w) == 1);
    REQUIRE(d.cr.secrets.count(r) == 1);
    CHECK(d.cr.secrets[w] == d.sr.secrets[r]);
    CHECK(d.cr.secrets[r] == d.sr.secrets[w]);
    CHECK_EQ(d.cr.secrets[w].first, std::uint16_t{0x1301});
    CHECK_EQ(d.cr.secrets[w].second.size(), 32u);
  }
  CHECK(d.cr.secrets.count(std::pair{quic_level::initial, true}) == 0); // QUIC's own (5.2)
  CHECK_EQ(d.cr.secret_order.size(), 4u);
  CHECK(d.cr.secret_order[0] == quic_level::handshake);
  CHECK(d.cr.secret_order[3] == quic_level::application);
}

TEST_CASE("quic: messages travel at their levels, without records or compatibility mode") {
  quic_duo<> d;
  d.make();
  REQUIRE(d.c->start(d.scratch));
  // The ClientHello alone, at Initial: a handshake message, not a record (type 1, not 22),
  // with an empty legacy_session_id (8.4) and the transport parameters (8.2).
  REQUIRE(d.cr.out.size() == 1);
  const bytes ch = d.cr.out[0].data;
  CHECK(d.cr.out[0].level == quic_level::initial);
  CHECK(ch[0] == std::byte{1});
  CHECK(ch[4 + 34] == std::byte{0});
  CHECK(has_extension(ch, ext::quic_transport_parameters));
  CHECK(has_extension(ch, ext::alpn));
  std::vector<std::pair<quic_level, std::byte>> seen;
  d.tamper = [&](bool, message& m) { seen.emplace_back(m.level, m.data[0]); };
  d.pump();
  REQUIRE(d.c->connected());
  REQUIRE(d.s->connected());
  // ServerHello at Initial; EncryptedExtensions, Certificate, CertificateVerify, server
  // Finished at Handshake; the client's Finished at Handshake; the ticket at 1-RTT.
  const std::vector<std::pair<quic_level, std::byte>> want{
      {quic_level::initial, std::byte{1}},    {quic_level::initial, std::byte{2}},
      {quic_level::handshake, std::byte{8}},  {quic_level::handshake, std::byte{11}},
      {quic_level::handshake, std::byte{15}}, {quic_level::handshake, std::byte{20}},
      {quic_level::handshake, std::byte{20}}, {quic_level::application, std::byte{4}}};
  CHECK_EQ(seen.size(), want.size());
  REQUIRE(seen.size() == want.size());
  for (std::size_t i = 0; i < seen.size(); ++i) {
    CHECK(seen[i].first == want[i].first);
    CHECK(seen[i].second == want[i].second);
  }
  CHECK_EQ(d.cr.tickets.size(), 1u);
}

TEST_CASE("quic: handshake bytes delivered one at a time") {
  quic_duo<> d;
  d.piece = 1;
  REQUIRE(d.run());
}

TEST_CASE("quic: every suite derives the level secrets of its hash") {
  {
    quic_duo<default_groups, default_groups, suite_list<aes_256_gcm_sha384>> d;
    REQUIRE(d.run());
    const auto& s = d.cr.secrets[std::pair{quic_level::application, true}];
    CHECK_EQ(s.first, std::uint16_t{0x1302});
    CHECK_EQ(s.second.size(), 48u);
  }
  {
    quic_duo<default_groups, default_groups, suite_list<chacha20_poly1305_sha256>> d;
    REQUIRE(d.run());
    const auto& s = d.sr.secrets[std::pair{quic_level::handshake, false}];
    CHECK_EQ(s.first, std::uint16_t{0x1303});
  }
}

TEST_CASE("quic: ALPN is required (8.1): no protocol in common is no_application_protocol") {
  { // none in common
    quic_duo<> d;
    d.server_alpn = {"h2"};
    CHECK(!d.run());
    CHECK(d.sf.failed);
    CHECK(d.sf.error == alert::no_application_protocol);
    CHECK(!d.sf.violation);
  }
  { // a server with no protocols configured cannot negotiate one
    quic_duo<> d;
    d.server_alpn = {};
    CHECK(!d.run());
    CHECK(d.sf.error == alert::no_application_protocol);
  }
  { // a ClientHello without ALPN
    quic_duo<> d;
    d.tamper = [](bool to_client, message& m) {
      if (!to_client && m.data[0] == std::byte{1})
        m.data = edit(m.data, ext::alpn);
    };
    d.make();
    REQUIRE(d.c->start(d.scratch));
    d.pump();
    CHECK(d.sf.error == alert::no_application_protocol);
  }
  { // a client must offer protocols
    quic_duo<> d;
    d.client_alpn = {};
    d.make();
    CHECK(!d.c->start(d.scratch));
  }
  { // EncryptedExtensions without ALPN: the client fails with no_application_protocol
    quic_duo<> d;
    d.tamper = [](bool to_client, message& m) {
      if (to_client && m.data[0] == std::byte{8})
        m.data = edit(m.data, ext::alpn);
    };
    CHECK(!d.run());
    CHECK(d.cf.failed);
    CHECK(d.cf.error == alert::no_application_protocol);
  }
}

TEST_CASE("quic: a refused ClientHello writes no alert record into the scratch (RFC 9001 4.8)") {
  quic_duo<> d;
  d.server_alpn = {"h2"};
  d.make();
  REQUIRE(d.c->start(d.scratch));
  REQUIRE(!d.cr.out.empty());
  const bytes hello = d.cr.out[0].data;
  bytes scratch(4096, std::byte{0xaa});
  auto r = d.s->provide(quic_level::initial, hello, scratch);
  REQUIRE(!r);
  CHECK(r.error() == alert::no_application_protocol);
  // The alert goes to QUIC as the error (CRYPTO_ERROR); nothing is framed as a record.
  CHECK(std::all_of(scratch.begin(), scratch.end(),
                    [](std::byte b) { return b == std::byte{0xaa}; }));
}

TEST_CASE("quic: no quic_transport_parameters is missing_extension (8.2), either way") {
  {
    quic_duo<> d;
    d.tamper = [](bool to_client, message& m) {
      if (!to_client && m.data[0] == std::byte{1})
        m.data = edit(m.data, ext::quic_transport_parameters);
    };
    CHECK(!d.run());
    CHECK(d.sf.error == alert::missing_extension);
  }
  {
    quic_duo<> d;
    d.tamper = [](bool to_client, message& m) {
      if (to_client && m.data[0] == std::byte{8})
        m.data = edit(m.data, ext::quic_transport_parameters);
    };
    CHECK(!d.run());
    CHECK(d.cf.error == alert::missing_extension);
    CHECK(!d.cf.violation);
  }
}

TEST_CASE("quic: a ClientHello with a legacy_session_id is PROTOCOL_VIOLATION (8.4)") {
  quic_duo<> d;
  const bytes sid(32, std::byte{0x5a});
  d.tamper = [&](bool to_client, message& m) {
    if (!to_client && m.data[0] == std::byte{1})
      m.data = edit(m.data, 0xffff, &sid);
  };
  CHECK(!d.run());
  CHECK(d.sf.failed);
  CHECK(d.sf.violation);
  CHECK(d.sr.out.empty()); // nothing answered: no ServerHello, no change_cipher_spec
}

TEST_CASE("quic: a KeyUpdate after the handshake is unexpected_message (RFC 9001 6)") {
  quic_duo<> d;
  REQUIRE(d.run());
  const message ku{quic_level::application,
                   {std::byte{24}, std::byte{0}, std::byte{0}, std::byte{1}, std::byte{0}}};
  d.give(*d.c, d.cr, d.cf, ku);
  CHECK(d.cf.failed);
  CHECK(d.cf.error == alert::unexpected_message);
  CHECK(!d.cf.violation);
  d.give(*d.s, d.sr, d.sf, ku);
  CHECK(d.sf.error == alert::unexpected_message);
}

TEST_CASE("quic: a KeyUpdate at Initial and Handshake is unexpected_message, never "
          "PROTOCOL_VIOLATION (RFC 9001 6)") {
  const bytes ku{std::byte{24}, std::byte{0}, std::byte{0}, std::byte{1}, std::byte{0}};
  const auto refused = [](const auto& f) {
    return f.failed && f.error == alert::unexpected_message && !f.violation;
  };
  { // Initial, in place of the ClientHello
    quic_duo<> d;
    d.make();
    d.give(*d.s, d.sr, d.sf, message{quic_level::initial, ku});
    CHECK(refused(d.sf));
  }
  // After the message that moves TLS to the next level, in the same CRYPTO data: 4.1.3
  // would make other bytes left there PROTOCOL_VIOLATION.
  for (const bool to_client : {false, true}) {
    for (const std::byte last : {std::byte{1}, std::byte{2}, std::byte{20}}) {
      if ((last == std::byte{1}) == to_client && last != std::byte{20})
        continue; // the ClientHello goes to the server, the ServerHello to the client
      quic_duo<> d;
      d.tamper = [&](bool tc, message& m) {
        if (tc == to_client && m.data[0] == last)
          m.data.insert(m.data.end(), ku.begin(), ku.end());
      };
      CHECK(!d.run());
      CHECK(refused(to_client ? d.cf : d.sf));
    }
  }
  { // Handshake, in place of the client's Finished
    quic_duo<> d;
    d.tamper = [&](bool tc, message& m) {
      if (!tc && m.data[0] == std::byte{20})
        m.data.insert(m.data.begin(), ku.begin(), ku.end());
    };
    CHECK(!d.run());
    CHECK(refused(d.sf));
  }
  { // at a level TLS has left, after the handshake
    quic_duo<> d;
    REQUIRE(d.run());
    d.give(*d.s, d.sr, d.sf, message{quic_level::handshake, ku});
    CHECK(refused(d.sf));
    d.give(*d.c, d.cr, d.cf, message{quic_level::initial, ku});
    CHECK(refused(d.cf));
  }
}

TEST_CASE("quic: handshake bytes at the wrong level (4.1.3)") {
  { // a later level than TLS reads: unexpected_message
    quic_duo<> d;
    d.tamper = [](bool to_client, message& m) {
      if (to_client && m.data[0] == std::byte{2})
        m.level = quic_level::handshake;
    };
    CHECK(!d.run());
    CHECK(d.cf.error == alert::unexpected_message);
    CHECK(!d.cf.violation);
  }
  { // more at a level TLS has left: PROTOCOL_VIOLATION
    quic_duo<> d;
    REQUIRE(d.run());
    d.give(*d.c, d.cr, d.cf, message{quic_level::initial, {std::byte{8}, std::byte{0}}});
    CHECK(d.cf.failed);
    CHECK(d.cf.violation);
    d.give(*d.s, d.sr, d.sf, message{quic_level::handshake, {std::byte{20}}});
    CHECK(d.sf.violation);
  }
  { // Initial bytes left unread when TLS moves to Handshake: PROTOCOL_VIOLATION
    quic_duo<> d;
    d.tamper = [](bool to_client, message& m) {
      if (to_client && m.data[0] == std::byte{2})
        m.data.insert(m.data.end(), {std::byte{8}, std::byte{0}, std::byte{0}, std::byte{2},
                                     std::byte{0}, std::byte{0}});
    };
    CHECK(!d.run());
    CHECK(d.cf.failed);
    CHECK(d.cf.violation);
  }
}

TEST_CASE("quic: a handler that refuses fails the handshake with internal_error") {
  for (int which = 0; which < 3; ++which) {
    quic_duo<> d;
    d.make();
    REQUIRE(d.c->start(d.scratch));
    d.sr.refuse_data = which == 0;
    d.sr.refuse_secret = which == 1;
    d.sr.refuse_params = which == 2;
    d.pump();
    CHECK(d.sf.failed);
    CHECK(d.sf.error == alert::internal_error);
  }
  { // nor without a handler at all
    quic_duo<> d;
    d.ccfg.alpn = d.client_alpn;
    client<quic_duo<>::CP, quic_duo<>::auth_t> c(d.ccfg, d.cstore);
    CHECK(!c.start(d.scratch));
  }
}

TEST_CASE("quic: a HelloRetryRequest stays at Initial, with no change_cipher_spec") {
  // The client's first share is X25519; the server takes only P-256.
  quic_duo<group_list<x25519, secp256r1>, group_list<secp256r1>> d;
  std::vector<std::pair<quic_level, std::byte>> seen;
  d.tamper = [&](bool, message& m) { seen.emplace_back(m.level, m.data[0]); };
  REQUIRE(d.run());
  CHECK(d.s->hello_retried());
  REQUIRE(seen.size() >= 4);
  // The first ClientHello, the HelloRetryRequest (a ServerHello), the second ClientHello
  // and the ServerHello, all at Initial.
  for (std::size_t i = 0; i < 4; ++i) {
    CHECK(seen[i].first == quic_level::initial);
    CHECK(seen[i].second == std::byte(i % 2 == 0 ? 1 : 2));
  }
  // Each ClientHello carried the parameters; QUIC gets those of the second, once.
  CHECK_EQ(d.sr.peer_calls, 1u);
}

TEST_CASE("quic: after a HelloRetryRequest the server hands QUIC the second ClientHello's "
          "transport parameters only") {
  // Review P11T-6: the first ClientHello's parameters were applied and the second's kept
  // beside them. Here the client's parameters change between the two hellos; QUIC must see
  // the second's (the ClientHello the handshake goes on with), and only those.
  quic_duo<group_list<x25519, secp256r1>, group_list<secp256r1>> d;
  const bytes second{std::byte{9}, std::byte{8}, std::byte{7}};
  d.tamper = [&](bool to_client, message& m) {
    if (to_client && m.data[0] == std::byte{2} && !d.c->hello_retried())
      d.ctp = second; // what the client's span refers to (same size, same storage)
  };
  REQUIRE(d.run());
  REQUIRE(d.s->hello_retried());
  CHECK(d.sr.peer == second);
  CHECK_EQ(d.sr.peer_calls, 1u);
}

TEST_CASE("quic: a ticket from a QUIC handshake resumes the next one") {
  quic_duo<> d;
  REQUIRE(d.run());
  REQUIRE(d.cr.tickets.size() == 1);
  const bytes ticket = d.cr.tickets[0];
  session sess = d.c->ticket().clone();
  sess.ticket = ticket;
  d.ccfg.resume = &sess;
  REQUIRE(d.run());
  CHECK(d.c->resumed());
  CHECK(d.s->resumed());
}

namespace {

// The server's NewSessionTicket with its empty extensions block replaced by early_data
// (42) holding `max` (review P11T-1).
void ticket_with_early_data(message& m, std::uint32_t max) {
  m.data.resize(m.data.size() - 2);
  const bytes ext{std::byte{0},
                  std::byte{8},
                  std::byte{0},
                  std::byte{42},
                  std::byte{0},
                  std::byte{4},
                  static_cast<std::byte>(max >> 24),
                  static_cast<std::byte>(max >> 16),
                  static_cast<std::byte>(max >> 8),
                  static_cast<std::byte>(max)};
  m.data.insert(m.data.end(), ext.begin(), ext.end());
  const std::size_t n = m.data.size() - 4;
  m.data[1] = static_cast<std::byte>(n >> 16);
  m.data[2] = static_cast<std::byte>(n >> 8);
  m.data[3] = static_cast<std::byte>(n);
}

} // namespace

TEST_CASE("quic: a NewSessionTicket whose early_data is not 0xffffffff is PROTOCOL_VIOLATION "
          "(RFC 9001 4.6.1)") {
  for (const std::uint32_t max : {std::uint32_t{5}, std::uint32_t{0}, std::uint32_t{0xfffffffe}}) {
    quic_duo<> d;
    d.tamper = [&](bool to_client, message& m) {
      if (to_client && m.data[0] == std::byte{4})
        ticket_with_early_data(m, max);
    };
    d.make();
    REQUIRE(d.c->start(d.scratch));
    d.pump();
    CHECK(d.cf.failed);
    CHECK(d.cf.violation);
    CHECK_EQ(d.cr.tickets.size(), 0u);
  }
  { // 0xffffffff is what 4.6.1 allows: the ticket is kept (and no 0-RTT is sent with it)
    quic_duo<> d;
    d.tamper = [](bool to_client, message& m) {
      if (to_client && m.data[0] == std::byte{4})
        ticket_with_early_data(m, 0xffffffffu);
    };
    REQUIRE(d.run());
    CHECK(!d.cf.failed);
    CHECK_EQ(d.cr.tickets.size(), 1u);
  }
}

TEST_CASE("quic: a post-handshake CertificateRequest is PROTOCOL_VIOLATION (RFC 9001 4.4)") {
  quic_duo<> d;
  REQUIRE(d.run());
  const message cr{quic_level::application,
                   {std::byte{13}, std::byte{0}, std::byte{0}, std::byte{11}, std::byte{0},
                    std::byte{0}, std::byte{8}, std::byte{0}, std::byte{13}, std::byte{0},
                    std::byte{4}, std::byte{0}, std::byte{2}, std::byte{4}, std::byte{3}}};
  d.give(*d.c, d.cr, d.cf, cr);
  CHECK(d.cf.failed);
  CHECK(d.cf.violation);
  // Any other unexpected message after the handshake stays CRYPTO_ERROR unexpected_message.
  quic_duo<> e;
  REQUIRE(e.run());
  e.give(
      *e.c, e.cr, e.cf,
      message{quic_level::application, {std::byte{8}, std::byte{0}, std::byte{0}, std::byte{0}}});
  CHECK(e.cf.failed);
  CHECK(e.cf.error == alert::unexpected_message);
  CHECK(!e.cf.violation);
}

TEST_CASE("quic: a received EndOfEarlyData is unexpected_message (RFC 9001 8.3)") {
  // Review P11T-14: 0-RTT is never accepted, so an EndOfEarlyData (before the client's
  // Finished, where TLS over TCP would have it) is refused, not taken.
  quic_duo<> d;
  d.tamper = [](bool to_client, message& m) {
    if (!to_client && m.level == quic_level::handshake && m.data[0] == std::byte{20})
      m.data.insert(m.data.begin(), {std::byte{5}, std::byte{0}, std::byte{0}, std::byte{0}});
  };
  CHECK(!d.run());
  CHECK(d.sf.failed);
  CHECK(d.sf.error == alert::unexpected_message);
  CHECK(!d.sf.violation);
}

namespace {

template <class P>
concept record_limit_wraps = requires { typename with_record_size_limit<P, 1024>; };
template <class P>
concept quic_wraps = requires { typename with_quic<P>; };

} // namespace

TEST_CASE("quic: with_record_size_limit and with_quic do not combine, in either order") {
  // Review P11T-4: with_quic refused the limit underneath it, but not on top of it, and a
  // QUIC-mode client then sent RFC 8449's extension.
  static_assert(!record_limit_wraps<with_quic<default_provider>>);
  static_assert(record_limit_wraps<default_provider>);
  static_assert(!quic_wraps<with_record_size_limit<default_provider, 1024>>);
  static_assert(quic_wraps<default_provider>);
  CHECK(true);
}

TEST_CASE("quic: a client handler that refuses the server's parameters fails with "
          "internal_error") {
  // Review P11T-20: the client's side of the rule had no test.
  quic_duo<> d;
  d.make();
  d.cr.refuse_params = true;
  REQUIRE(d.c->start(d.scratch));
  d.pump();
  CHECK(d.cf.failed);
  CHECK(d.cf.error == alert::internal_error);
  CHECK(!d.cf.violation);
  CHECK(!d.c->connected());
}

TEST_CASE("quic: a kept ticket too large for the ClientHello's scratch: a full handshake, "
          "not a failure") {
  // Review P11T-2, P11T-19: the ticket's size is the server's choice. A ClientHello that
  // would not fit is written without the session (never handed over truncated), and the
  // handshake goes on as a full one.
  quic_duo<> d;
  REQUIRE(d.run());
  REQUIRE(d.cr.tickets.size() == 1);
  session sess = d.c->ticket().clone();
  const bytes big(d.scratch.size() + 1000, std::byte{0x42});
  sess.ticket = big;
  d.ccfg.resume = &sess;
  d.make();
  REQUIRE(d.c->start(d.scratch));
  CHECK(d.c->resumption_dropped());
  REQUIRE(d.cr.out.size() == 1);
  CHECK(d.cr.out[0].data.size() < d.scratch.size());
  CHECK(!has_extension(d.cr.out[0].data, ext::pre_shared_key));
  d.pump();
  CHECK(d.c->connected());
  CHECK(d.s->connected());
  CHECK(!d.c->resumed());
  // A ticket that fits is still offered.
  REQUIRE(!d.cr.tickets.empty());
  sess.ticket = d.cr.tickets[0];
  d.make();
  REQUIRE(d.c->start(d.scratch));
  CHECK(!d.c->resumption_dropped());
  CHECK(has_extension(d.cr.out[0].data, ext::pre_shared_key));
}

namespace {

struct peek_quic_server : server<quic_duo<>::SP, p256_signer> {
  static auto res_master() { return &peek_quic_server::res_master_; }
};

} // namespace

TEST_CASE("quic: the server wipes the resumption master secret once its tickets are out") {
  // Review P11T-11: a QUIC server's machine lives as long as the connection.
  quic_duo<> d;
  REQUIRE(d.run());
  REQUIRE(d.cr.tickets.size() == 1);
  for (const auto b : ((*d.s).*peek_quic_server::res_master()).view())
    REQUIRE(b == std::byte{0});
  CHECK(true);
}

TEST_CASE("quic: over TCP, a ClientHello with quic_transport_parameters is unsupported_extension") {
  // The QUIC client's hello, framed as a record, to a TLS server (RFC 9001 8.2).
  quic_duo<> q;
  q.make();
  REQUIRE(q.c->start(q.scratch));
  const bytes& ch = q.cr.out[0].data;
  bytes rec{std::byte{22}, std::byte{3}, std::byte{1}, static_cast<std::byte>(ch.size() >> 8),
            static_cast<std::byte>(ch.size())};
  rec.insert(rec.end(), ch.begin(), ch.end());
  std::vector<std::string_view> alpn{"h3"};
  server_config<tcp_server<default_provider>, p256_signer> cfg{
      .random = q.srng.drbg, .clock = clock_ref(q.clock), .certificates = q.chain, .key = q.key};
  cfg.alpn = alpn;
  bytes store(4096);
  server<tcp_server<default_provider>, p256_signer> s(cfg, store);
  side ss;
  (void)deliver(s, ss, rec);
  CHECK(ss.failed);
  CHECK(ss.error == alert::unsupported_extension);
  // Without the extension the same hello is accepted.
  const bytes plain = edit(ch, ext::quic_transport_parameters);
  bytes rec2{std::byte{22}, std::byte{3}, std::byte{1}, static_cast<std::byte>(plain.size() >> 8),
             static_cast<std::byte>(plain.size())};
  rec2.insert(rec2.end(), plain.begin(), plain.end());
  server<tcp_server<default_provider>, p256_signer> s2(cfg, store);
  side ss2;
  (void)deliver(s2, ss2, rec2);
  CHECK(!ss2.failed);
}

namespace {

template <class P>
concept option_wraps = requires { typename with_quic_option<P>; };

} // namespace

TEST_CASE("quic: with_quic_option refuses with_quic and the record size limit under it, and "
          "a limit over it") {
  CHECK(!option_wraps<with_quic<default_provider>>);
  CHECK(!option_wraps<with_record_size_limit<default_provider, 1024>>);
  CHECK(!record_limit_wraps<with_quic_option<default_provider>>);
  CHECK(option_wraps<default_provider>);
  CHECK(quic_capable<with_quic_option<default_provider>>);
  CHECK(!is_quic<with_quic_option<default_provider>>);
  CHECK(!quic_capable<default_provider>);
}

#if VTR_TLS_QUIC_OPTION
namespace {

// The QUIC client's first ClientHello, without quic_transport_parameters, as a record.
bytes tcp_hello(quic_duo<>& q) {
  q.make();
  REQUIRE(q.c->start(q.scratch));
  const bytes plain = edit(q.cr.out[0].data, ext::quic_transport_parameters);
  bytes rec{std::byte{22}, std::byte{3}, std::byte{1}, static_cast<std::byte>(plain.size() >> 8),
            static_cast<std::byte>(plain.size())};
  rec.insert(rec.end(), plain.begin(), plain.end());
  return rec;
}

} // namespace

TEST_CASE("quic option: one server type: over_quic() only after set_quic()") {
  quic_duo<> q;
  bytes store(4096);
  server<quic_duo<>::SP, p256_signer> s(q.scfg, store);
  CHECK(!s.over_quic());
  s.set_quic(q.sr, q.stp);
  CHECK(s.over_quic());
  REQUIRE(q.run());
  CHECK(q.s->over_quic());
}

TEST_CASE("quic option: a stream connection refuses provide() without failing, and a later "
          "set_quic() is ignored") {
  quic_duo<> q;
  const bytes rec = tcp_hello(q);
  bytes store(4096);
  server<quic_duo<>::SP, p256_signer> s(q.scfg, store);
  const std::byte some[1] = {std::byte{1}};
  auto r = s.provide(quic_level::initial, some, q.scratch);
  REQUIRE(!r);
  CHECK(r.error() == alert::internal_error);
  CHECK(!s.failed());
  side ss;
  const bytes flight = deliver(s, ss, rec);
  CHECK(!ss.failed);
  CHECK(!flight.empty());
  s.set_quic(q.sr, q.stp);
  CHECK(!s.over_quic());
  CHECK(q.sr.out.empty()); // nothing went to the handler
}

TEST_CASE("quic option: a QUIC connection refuses the record calls") {
  quic_duo<> q;
  REQUIRE(q.run());
  bytes out(4096), in(16);
  const auto st = q.s->receive(in, out);
  CHECK(st.what == event::failed);
  CHECK(st.error == alert::internal_error);
  CHECK(st.written == 0);
  quic_duo<> w;
  REQUIRE(w.run());
  const std::byte data[4] = {};
  auto wr = w.s->write(data, out);
  REQUIRE(!wr);
  CHECK(wr.error() == alert::internal_error);
  auto ku = w.s->update_key(false, out);
  REQUIRE(!ku);
  CHECK(ku.error() == alert::internal_error);
  auto cl = w.s->close(out);
  REQUIRE(!cl);
  CHECK(cl.error() == alert::internal_error);
  CHECK(w.s->connected());
}
#endif
