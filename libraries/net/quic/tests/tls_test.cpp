// QUIC over the project's TLS 1.3 (vtr/quic/tls_adapter.hpp, RFC 9001): a client and a
// server connection behind an endpoint, each with a real tls::client or tls::server in
// QUIC mode, on the in-memory link of harness.hpp. Handshakes authenticated by a
// certificate chain, transfers, the three suites, lossy links, Retry, resumption; and the
// failures: ALPN, an unknown CA, a wrong server name, a session that reports a protocol
// violation.
#include <memory>
#include <optional>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/testing/testing.hpp>

#include "../../../security/tls/tests/harness.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
namespace tt = vtr::tls::testing;

namespace {

using p256_signer = vtr::crypto::ecdsa_p256_sha256::signer;

p256_signer p256_key() {
  return *p256_signer::from_private(
      std::span<const std::byte, 32>(tt::cert("key_p256").data(), 32));
}

// The TLS side of a harness: the configs, a client session and the server's.
template <class P = tls::default_provider, class Client = tls_client_session<P>,
          class Server = tls_server_session<P, p256_signer>>
struct tls_pair {
  using client_t = Client;
  using server_t = Server;
  tt::fixed_clock clock;
  tt::seeded_drbg crng{11}, srng{12};
  tt::anchors trust{"root_p256"};
  tls::x509_authenticator<typename P::schemes> auth{trust.list};
  p256_signer key = p256_key();
  std::vector<std::span<const std::byte>> chain{tt::cert("leaf_p256")};
  tls::ticket_keys<> tickets;
  std::vector<std::string_view> client_alpn{"h3"}, server_alpn{"h3"};
  typename client_t::config ccfg{.random = crng.drbg,
                                 .clock = tls::clock_ref(clock),
                                 .authenticator = auth,
                                 .server_name = "server.test"};
  typename server_t::config scfg{
      .random = srng.drbg, .clock = tls::clock_ref(clock), .certificates = {}, .key = key};
  std::unique_ptr<client_t> c;
  std::unique_ptr<server_t> s;
  int made = 0;

  tls_pair() { REQUIRE(tickets.rotate(srng)); }

  // Makes the sessions and gives them to `h` (the server's for each new connection).
  void attach(harness& h) {
    scfg.certificates = chain;
    scfg.alpn = server_alpn;
    scfg.tickets = tls::ticket_ref(tickets);
    ccfg.alpn = client_alpn;
    c = std::make_unique<client_t>(ccfg);
    s = std::make_unique<server_t>(scfg);
    made = 0;
    h.client_tls = c.get();
    h.server_tls = [this]() -> tls_session* {
      if (made++ > 0)
        s->reset();
      return s.get();
    };
  }
};

std::uint64_t close_code(const connection& c) { return c.close_reason().code; }

bool exchange(harness& h, std::size_t up_n, std::size_t down_n, duration limit) {
  const auto id = h.client.open_stream(stream_kind::bidi);
  if (!id)
    return false;
  transfer up{h.client, h.server, *id, pattern(up_n, 1)};
  transfer down{h.server, h.client, *id, pattern(down_n, 2)};
  const bool done = h.run_until(
      [&] {
        up.pump();
        down.pump();
        return up.fin && down.fin;
      },
      limit);
  return done && up.got == up.data && down.got == down.data;
}

} // namespace

TEST_CASE("quic tls: a TLS 1.3 handshake with a certificate, then 100 KB each way") {
  harness h;
  h.ccfg->max_streams_bidi = 7;
  tls_pair<> t;
  t.attach(h);
  REQUIRE(h.handshake());
  CHECK(h.client.state() == conn_state::established);
  CHECK(h.server.state() == conn_state::established);
  // The server's chain was validated for server.test, and ALPN agreed (RFC 9001 8.1).
  CHECK_EQ(std::string(t.c->machine().alpn()), "h3");
  CHECK_EQ(std::string(t.s->machine().alpn()), "h3");
  CHECK_EQ(t.c->machine().cipher_suite(), std::uint16_t{0x1301});
  CHECK(t.c->machine().signature_scheme() != 0);
  // The transport parameters crossed in the TLS extension (8.2) and were applied.
  CHECK_EQ(h.client.peer_parameters().initial_max_data, h.scfg->max_data);
  CHECK_EQ(h.server.peer_parameters().initial_max_streams_bidi, h.ccfg->max_streams_bidi);
  CHECK(h.client.peer_parameters().original_dcid == h.client.original_dcid());
  CHECK(exchange(h, 100'000, 100'000, time::seconds(60)));
  CHECK_EQ(h.client.statistics().lost_packets, 0u);
}

TEST_CASE("quic tls: over with_quic_option the session's machine is the TCP server's type, "
          "and the handshake and a transfer complete") {
  using shared = tls::with_quic_option<tls::default_provider>;
  using session = tls_server_session<shared, p256_signer>;
  CHECK((std::is_same_v<std::remove_cvref_t<decltype(std::declval<session&>().machine())>,
                        tls::server<shared, p256_signer>>));
  // A client takes the provider as QUIC only (with_quic over it).
  CHECK(tls::is_quic<tls_client_session<shared>::provider>);
  harness h;
  h.ccfg->max_streams_bidi = 7;
  tls_pair<shared> t;
  t.attach(h);
  REQUIRE(h.handshake());
  CHECK(t.s->machine().over_quic());
  CHECK_EQ(std::string(t.s->machine().alpn()), "h3");
  CHECK_EQ(h.server.peer_parameters().initial_max_streams_bidi, h.ccfg->max_streams_bidi);
  CHECK(exchange(h, 20'000, 20'000, time::seconds(30)));
}

TEST_CASE("quic tls: each TLS 1.3 suite keys the packets") {
  {
    harness h;
    tls_pair<tls::provider<tls::suite_list<tls::aes_256_gcm_sha384>, tls::default_groups,
                           tls::default_schemes>>
        t;
    t.attach(h);
    REQUIRE(h.handshake());
    CHECK_EQ(t.s->machine().cipher_suite(), std::uint16_t{0x1302});
    CHECK(exchange(h, 20'000, 20'000, time::seconds(30)));
  }
  {
    harness h;
    tls_pair<tls::provider<tls::suite_list<tls::chacha20_poly1305_sha256>, tls::default_groups,
                           tls::default_schemes>>
        t;
    t.attach(h);
    REQUIRE(h.handshake());
    CHECK_EQ(t.s->machine().cipher_suite(), std::uint16_t{0x1303});
    CHECK(exchange(h, 20'000, 20'000, time::seconds(30)));
  }
}

TEST_CASE("quic tls: a HelloRetryRequest at Initial, then the handshake completes") {
  harness h;
  // The client's first share is X25519; the server takes only P-256.
  using CP = tls::provider<tls::default_suites, tls::group_list<tls::x25519, tls::secp256r1>,
                           tls::default_schemes>;
  using SP =
      tls::provider<tls::default_suites, tls::group_list<tls::secp256r1>, tls::default_schemes>;
  tls_pair<CP> tc;
  tls_pair<SP> ts;
  tc.attach(h);
  ts.attach(h);
  h.client_tls = tc.c.get();
  REQUIRE(h.handshake());
  CHECK(ts.s->machine().hello_retried());
  CHECK(exchange(h, 5'000, 5'000, time::seconds(30)));
}

TEST_CASE("quic tls: lossy links (loss, duplication, reordering, corruption) under fixed seeds") {
  for (std::uint64_t seed = 1; seed <= 6; ++seed) {
    harness_options o;
    o.seed = seed;
    o.link = {.loss = 0.1,
              .duplicate = 0.05,
              .reorder = 0.2,
              .corrupt = 0.03,
              .latency = time::milliseconds(15)};
    harness h(o);
    tls_pair<> t;
    t.attach(h);
    REQUIRE(h.handshake(time::seconds(120)));
    CHECK(exchange(h, 30'000, 30'000, time::seconds(300)));
  }
}

TEST_CASE("quic tls: Retry, then the retry_source_connection_id is authenticated by TLS") {
  harness_options o;
  o.require_retry = true;
  harness h(o);
  tls_pair<> t;
  t.attach(h);
  REQUIRE(h.handshake());
  CHECK(h.client.peer_parameters().has_retry_scid);
  CHECK(exchange(h, 2'000, 2'000, time::seconds(30)));
}

TEST_CASE("quic tls: a ticket from one connection resumes the next") {
  tls_pair<> t;
  std::vector<std::byte> ticket;
  tls::session sess;
  {
    harness h;
    t.attach(h);
    REQUIRE(h.handshake());
    // The ticket comes in a CRYPTO frame at 1-RTT after the handshake.
    REQUIRE(h.run_until([&] { return t.c->ticket() != nullptr; }, time::seconds(5)));
    CHECK(!t.c->machine().resumed());
    ticket.assign(t.c->ticket()->ticket.begin(), t.c->ticket()->ticket.end());
    sess = t.c->ticket()->clone();
    sess.ticket = ticket;
  }
  harness h;
  t.ccfg.resume = &sess;
  t.attach(h);
  REQUIRE(h.handshake());
  CHECK(t.c->machine().resumed());
  CHECK(t.s->machine().resumed());
  CHECK(exchange(h, 1'000, 1'000, time::seconds(30)));
}

TEST_CASE("quic tls: a kept ticket of any size starts the next connection (resumed or full)") {
  // Review P11T-2: the ClientHello was written into a fixed 1024-byte scratch, so a kept
  // ticket of about 750 bytes or more (the server's choice) failed every later connection
  // at start. Now the scratch has room for a ticket of `Ticket` bytes, and a ClientHello
  // that still does not fit goes without the session (a full handshake).
  tls_pair<> t;
  tls::session sess;
  {
    harness h;
    t.attach(h);
    REQUIRE(h.handshake());
    REQUIRE(h.run_until([&] { return t.c->ticket() != nullptr; }, time::seconds(5)));
    sess = t.c->ticket()->clone();
  }
  for (const std::size_t n : {400u, 800u, 1024u, 3000u, 20000u}) {
    const std::vector<std::byte> big(n, std::byte{0x42}); // a ticket another server might issue
    sess.ticket = big;
    harness h;
    t.ccfg.resume = &sess;
    t.attach(h);
    // This server does not know the ticket: a full handshake either way.
    REQUIRE(h.handshake());
    CHECK(!t.c->machine().resumed());
    CHECK_EQ(t.c->machine().resumption_dropped(), n > 1024u); // offered while it fits
  }
}

TEST_CASE("quic tls: a ticket larger than the client session's Ticket is not kept") {
  // Review P11T-18: the bound before the copy into the session's ticket storage.
  using small =
      tls_client_session<tls::default_provider,
                         tls::x509_authenticator<tls::default_provider::schemes>, 16384, 32>;
  tls_pair<tls::default_provider, small> t;
  harness h;
  t.attach(h);
  REQUIRE(h.handshake());
  // The TLS machine has the ticket (its lifetime is set); the session did not keep it.
  REQUIRE(h.run_until([&] { return t.c->machine().ticket().lifetime != 0; }, time::seconds(5)));
  CHECK(t.c->ticket() == nullptr);
  CHECK(exchange(h, 1'000, 1'000, time::seconds(30)));
}

TEST_CASE("quic tls: transport parameters larger than the session's Params fail the handshake") {
  // Review P11T-5, P11T-17: the bound before the copy of the peer's parameters is a
  // template parameter, and more than it is CRYPTO_ERROR internal_error on that side.
  using P = tls::default_provider;
  constexpr std::uint64_t internal = 0x100u + alert_internal_error;
  { // the client's limit
    using small_client =
        tls_client_session<P, tls::x509_authenticator<P::schemes>, 16384, 1024, 2048, 16>;
    tls_pair<P, small_client> t;
    harness h;
    t.attach(h);
    REQUIRE(h.start());
    h.run_until([&] { return h.client.state() == conn_state::closed; }, time::seconds(10));
    CHECK(!h.client.handshake_confirmed());
    CHECK_EQ(close_code(h.client), internal);
    CHECK(h.client.close_reason().local);
    CHECK(t.c->peer_transport_parameters().empty());
  }
  { // the server's
    using small_server = tls_server_session<P, p256_signer, 4096, 8192, 16>;
    tls_pair<P, tls_client_session<P>, small_server> t;
    harness h;
    t.attach(h);
    REQUIRE(h.start());
    h.run_until([&] { return h.client.state() == conn_state::closed; }, time::seconds(10));
    CHECK(!h.client.handshake_confirmed());
    CHECK_EQ(close_code(h.server), internal);
    CHECK(h.server.close_reason().local);
  }
}

TEST_CASE("quic tls: a server flight larger than the connection's CRYPTO buffer fails with "
          "internal_error") {
  // Review P11T-7: the server's whole Handshake flight goes into the level's CRYPTO send
  // buffer (CryptoBuffer, 4096 in this harness's storage) in one call; the session's
  // Scratch (8192) only bounds one message. A chain past the buffer is the documented
  // limit, not a promise the session's Scratch makes.
  constexpr std::uint64_t internal = 0x100u + alert_internal_error;
  tls_pair<> t;
  const auto leaf = tt::cert("leaf_p256");
  t.chain.clear();
  for (std::size_t total = 0; total <= 4096; total += leaf.size())
    t.chain.push_back(leaf);
  REQUIRE(t.chain.size() * leaf.size() < 8192); // the message fits Scratch, not the buffer
  harness h;
  t.attach(h);
  REQUIRE(h.start());
  h.run_until([&] { return h.client.state() == conn_state::closed; }, time::seconds(10));
  CHECK(!h.client.handshake_confirmed());
  CHECK_EQ(close_code(h.server), internal);
  CHECK(h.server.close_reason().local);
}

TEST_CASE("quic tls: no protocol in common closes with CRYPTO_ERROR 0x178 (RFC 9001 8.1)") {
  harness h;
  tls_pair<> t;
  t.server_alpn = {"h3-29"};
  t.attach(h);
  REQUIRE(h.start());
  h.run_until([&] { return h.client.state() == conn_state::closed; }, time::seconds(10));
  CHECK(!h.client.handshake_confirmed());
  CHECK_EQ(close_code(h.server), 0x178u);
  CHECK(h.server.close_reason().local);
  // The client learns why from the server's CONNECTION_CLOSE.
  CHECK_EQ(close_code(h.client), 0x178u);
  CHECK(!h.client.close_reason().local);
}

TEST_CASE("quic tls: a chain from an unknown CA, or for another name, fails the client") {
  { // trusted roots that did not sign the chain: the client's alert, as CRYPTO_ERROR
    harness h;
    tls_pair<> t;
    t.attach(h);
    tt::anchors other{"root_rsa"};
    tls::x509_authenticator<tls::default_provider::schemes> auth2{other.list};
    tls_pair<>::client_t c2(tls_pair<>::client_t::config{.random = t.crng.drbg,
                                                         .clock = tls::clock_ref(t.clock),
                                                         .authenticator = auth2,
                                                         .server_name = "server.test",
                                                         .alpn = t.client_alpn});
    h.client_tls = &c2;
    REQUIRE(h.start());
    h.run_until([&] { return h.client.state() == conn_state::closed; }, time::seconds(10));
    CHECK(!h.client.handshake_confirmed());
    CHECK(h.client.close_reason().local);
    const auto code = close_code(h.client);
    CHECK(code > 0x100u);
    CHECK(code < 0x200u);
    CHECK(h.server.state() != conn_state::established || close_code(h.server) == code);
  }
  { // the right CA, the wrong name
    harness h;
    tls_pair<> t;
    t.ccfg.server_name = "other.test";
    t.attach(h);
    REQUIRE(h.start());
    h.run_until([&] { return h.client.state() == conn_state::closed; }, time::seconds(10));
    CHECK(!h.client.handshake_confirmed());
    const auto code = close_code(h.client);
    CHECK(code > 0x100u);
    CHECK(code < 0x200u);
  }
}

namespace {

// A sink that keeps what each level wrote and accepts every secret.
struct recording_sink final : handshake_sink {
  std::vector<std::byte> out[3];
  bool write_handshake(level l, std::span<const std::byte> d) noexcept override {
    auto& o = out[static_cast<int>(l)];
    o.insert(o.end(), d.begin(), d.end());
    return true;
  }
  bool set_write_secret(level, cipher_suite, std::span<const std::byte>) noexcept override {
    return true;
  }
  bool set_read_secret(level, cipher_suite, std::span<const std::byte>) noexcept override {
    return true;
  }
};

} // namespace

TEST_CASE("quic tls: the adapter reports bytes at a level TLS has left as a protocol "
          "violation") {
  // RFC 9001 4.1.3: once the server reads Handshake, more Initial CRYPTO data is a
  // PROTOCOL_VIOLATION; data at a level it does not read yet is unexpected_message.
  for (const bool earlier : {true, false}) {
    tls_pair<> t;
    harness h;
    t.attach(h);
    const std::byte params[] = {std::byte{0x01}, std::byte{0x01}, std::byte{0x00}};
    t.c->set_transport_parameters(params);
    t.s->set_transport_parameters(params);
    recording_sink cs, ss;
    REQUIRE(static_cast<bool>(t.c->start(cs)));
    REQUIRE(!cs.out[0].empty());
    REQUIRE(static_cast<bool>(t.s->provide(level::initial, cs.out[0], ss)));
    REQUIRE(!ss.out[1].empty()); // the server moved on to Handshake
    const std::byte junk[] = {std::byte{0x01}, std::byte{0x00}};
    const auto st = t.s->provide(earlier ? level::initial : level::application, junk, ss);
    CHECK(!st);
    CHECK_EQ(st.violation, earlier);
    if (earlier)
      CHECK(st.error() == transport_error::protocol_violation);
    else
      CHECK(st.error() == crypto_alert(alert_unexpected_message));
  }
}

namespace {

// A session whose provide() reports what RFC 9001 calls a PROTOCOL_VIOLATION (4.1.3,
// 8.4), around the real server's.
struct violating final : tls_session {
  tls_session& inner;
  explicit violating(tls_session& s) : inner(s) {}
  void set_transport_parameters(std::span<const std::byte> e) noexcept override {
    inner.set_transport_parameters(e);
  }
  tls_status start(handshake_sink& s) noexcept override { return inner.start(s); }
  tls_status provide(level, std::span<const std::byte>, handshake_sink&) noexcept override {
    return tls_status::protocol_violation();
  }
  std::span<const std::byte> peer_transport_parameters() const noexcept override {
    return inner.peer_transport_parameters();
  }
  bool complete() const noexcept override { return inner.complete(); }
};

} // namespace

TEST_CASE("quic tls: a session's protocol violation closes with PROTOCOL_VIOLATION, not "
          "CRYPTO_ERROR") {
  harness h;
  tls_pair<> t;
  t.attach(h);
  violating v(*t.s);
  h.server_tls = [&]() -> tls_session* { return &v; };
  REQUIRE(h.start());
  h.run_until([&] { return h.client.state() == conn_state::closed; }, time::seconds(10));
  CHECK_EQ(close_code(h.server), 0x0au);
  CHECK_EQ(close_code(h.client), 0x0au);
}
