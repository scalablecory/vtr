// The server endpoint: routing by connection ID, Version Negotiation, Retry tokens,
// stateless resets (smaller than their trigger, rate limited), and refusals.
#include <memory>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "decode.hpp"
#include "util.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;

namespace {

// Random numbers that may stop.
struct entropy_that_stops {
  random::seeded_source source{3};
  bool stopped = false;
  bool fill(std::span<std::byte> out) noexcept { return !stopped && source.fill(out); }
};

struct rig {
  entropy_that_stops ent;
  std::array<std::byte, 32> key{};
  config cfg{.entropy = random::entropy_ref(ent), .static_key = key};
  std::unique_ptr<storage> st1 = std::make_unique<storage>(), st2 = std::make_unique<storage>();
  connection c1{st1->memory()}, c2{st2->memory()};
  fake_tls t1{{.side = role::server, .seed = 7}}, t2{{.side = role::server, .seed = 8}};
  connection* slots[2] = {&c1, &c2};
  bool refuse = false;
  std::size_t most_sessions, sessions = 0; // counted with a bound only; 0: there is none
  std::unique_ptr<endpoint> ep;
  instant now{5'000'000'000};

  explicit rig(bool retry = false, std::uint32_t resets = 16, std::size_t reserve = 0,
               std::size_t most = 0)
      : most_sessions(most) {
    endpoint_config ec{.connection = cfg,
                       .tls = {this, &rig::make, most != 0 ? &rig::done : nullptr}};
    ec.require_retry = retry;
    ec.resets_per_window = resets;
    ec.retry_reserve = reserve;
    ep = std::make_unique<endpoint>(ec, std::span<connection* const>(slots));
  }
  static tls_session* make(void* ctx, std::size_t i) noexcept {
    auto* r = static_cast<rig*>(ctx);
    if (r->refuse || (r->most_sessions != 0 && r->sessions == r->most_sessions))
      return nullptr;
    ++r->sessions;
    return i == 0 ? static_cast<tls_session*>(&r->t1) : &r->t2;
  }
  static void done(void* ctx, std::size_t) noexcept { --static_cast<rig*>(ctx)->sessions; }
};

// A client's first datagram.
struct client_side {
  random::seeded_source ent;
  std::array<std::byte, 32> key{};
  config cfg{.entropy = random::entropy_ref(ent), .static_key = key};
  std::unique_ptr<storage> st = std::make_unique<storage>();
  connection c{st->memory()};
  fake_tls tls;
  std::array<std::byte, 1500> out{};
  explicit client_side(std::uint64_t seed)
      : ent(seed), tls({.seed = static_cast<std::uint8_t>(seed)}) {}
  std::vector<std::byte> first(instant now) {
    REQUIRE(c.connect(cfg, tls, addr(2, 443), now));
    const auto d = c.send(out, now);
    REQUIRE(d.size >= 1200);
    return {out.begin(), out.begin() + static_cast<std::ptrdiff_t>(d.size)};
  }
};

} // namespace

TEST_CASE("quic endpoint: two clients get two connections; datagrams route by CID") {
  rig r;
  client_side a(11), b(12);
  std::array<std::byte, 1500> reply{};
  auto da = a.first(r.now);
  auto db = b.first(r.now);
  const auto ra = r.ep->receive(da, addr(1, 1000), r.now, reply);
  const auto rb = r.ep->receive(db, addr(1, 1001), r.now, reply);
  REQUIRE(ra.accepted);
  REQUIRE(rb.accepted);
  CHECK(ra.conn == &r.c1);
  CHECK(rb.conn == &r.c2);
  // A retransmission of a's Initial goes to a's connection, not a new one.
  auto again = da;
  const auto ra2 = r.ep->receive(again, addr(1, 1000), r.now, reply);
  CHECK(ra2.conn == &r.c1);
  CHECK(!ra2.accepted);
  // A third client finds no free slot: a Retry (address validation first, P11Q-2).
  client_side c(13);
  auto dc = c.first(r.now);
  const auto rc = r.ep->receive(dc, addr(1, 1002), r.now, reply);
  CHECK(rc.conn == nullptr);
  CHECK(rc.reply > 0);
  CHECK_EQ(r.ep->statistics().retries, 1u);
  CHECK_EQ(r.ep->statistics().accepted, 2u);
  CHECK_EQ(r.ep->statistics().routed, 1u);
}

TEST_CASE("quic endpoint: an Initial in a datagram under 1200 bytes starts nothing") {
  rig r;
  // A well-formed Initial (a PING) in a 1199-byte datagram.
  const auto dcid = hex("0102030405060708"), scid = hex("aabbccdd");
  packet_key rd, wr;
  initial_keys(dcid, role::client, rd, wr);
  auto d = seal_packet(wr, packet_type::initial, dcid, scid, 0, hex("01"), 1199);
  REQUIRE(d.size() == 1199);
  std::array<std::byte, 1500> reply{};
  const auto res = r.ep->receive(d, addr(1, 1), r.now, reply);
  CHECK(res.conn == nullptr);
  CHECK_EQ(r.ep->statistics().short_initials, 1u);
  CHECK(r.c1.state() == conn_state::idle);
}

TEST_CASE("quic endpoint: the TLS factory refusing leaves the slot free") {
  rig r;
  r.refuse = true;
  client_side a(22);
  auto d = a.first(r.now);
  std::array<std::byte, 1500> reply{};
  CHECK(r.ep->receive(d, addr(1, 1), r.now, reply).conn == nullptr);
  CHECK(r.c1.state() == conn_state::idle);
  r.refuse = false;
  const auto taken = r.ep->receive(d, addr(1, 1), r.now, reply);
  CHECK(taken.accepted);
  CHECK_EQ(taken.reply, 0u); // no refusal, no Retry
}

TEST_CASE("quic endpoint: a refused client gets CONNECTION_REFUSED in an Initial, within 3x "
          "(5.2.2)") {
  rig r;
  r.refuse = true;
  client_side a(23);
  auto d = a.first(r.now);
  std::array<std::byte, 1500> reply{};
  // It has to prove its address first.
  const auto asked = r.ep->receive(d, addr(1, 1), r.now, reply);
  CHECK_EQ(r.ep->statistics().retries, 1u);
  a.c.receive(std::span(reply.data(), asked.reply), addr(2, 443), 0, r.now);
  const auto again = a.c.send(a.out, r.now);
  REQUIRE(again.size >= 1200);
  d.assign(a.out.begin(), a.out.begin() + static_cast<std::ptrdiff_t>(again.size));
  const auto res = r.ep->receive(d, addr(1, 1), r.now, reply);
  CHECK_EQ(r.ep->statistics().refused, 1u);
  CHECK(res.conn == nullptr);
  REQUIRE(res.reply > 0);
  CHECK(res.reply <= 3 * d.size()); // 8.1
  CHECK(res.reply < 100);           // one small packet, not padded
  // One Initial, from the client's DCID to its SCID, that it opens and obeys.
  header h, ch;
  REQUIRE(parse_header(d, 0, ch) == header_status::ok);
  REQUIRE(parse_header(std::span(reply.data(), res.reply), 0, h) == header_status::ok);
  CHECK(h.type == packet_type::initial);
  CHECK_EQ(h.length, res.reply);
  CHECK(same(h.dcid, ch.scid));
  CHECK(same(h.scid, ch.dcid));
  CHECK(h.token.empty());
  a.c.receive(std::span(reply.data(), res.reply), addr(2, 443), 0, r.now);
  CHECK(a.c.state() == conn_state::draining);
  CHECK(!a.c.close_reason().local);
  CHECK(!a.c.close_reason().app);
  CHECK_EQ(a.c.close_reason().code,
           static_cast<std::uint64_t>(transport_error::connection_refused));
}

TEST_CASE("quic endpoint: refuse ends a connection that it took, and its client hears that "
          "the server takes no new one") {
  rig r;
  client_side a(24), b(25);
  std::array<std::byte, 1500> reply{};
  auto d = a.first(r.now), other = b.first(r.now);
  const auto taken = r.ep->receive(d, addr(1, 1), r.now, reply);
  REQUIRE(taken.accepted);
  REQUIRE(r.ep->receive(other, addr(1, 2), r.now, reply).accepted);
  endpoint::refuse(*taken.conn);
  CHECK(taken.conn->state() == conn_state::closing);
  CHECK(r.c2.state() == conn_state::handshaking);
  const auto last = taken.conn->send(reply, r.now);
  REQUIRE(last.size > 0);
  a.c.receive(std::span(reply.data(), last.size), addr(2, 443), 0, r.now);
  CHECK(a.c.state() == conn_state::draining);
  CHECK(!a.c.close_reason().local);
  CHECK(!a.c.close_reason().app);
  CHECK_EQ(a.c.close_reason().code,
           static_cast<std::uint64_t>(transport_error::connection_refused));
}

TEST_CASE("quic endpoint: Version Negotiation for an unknown version, only for 1200 bytes") {
  rig r;
  std::vector<std::byte> d(1200);
  const auto head = hex("c0"
                        "1a2a3a4a"
                        "04"
                        "01020304"
                        "02"
                        "0506");
  std::copy(head.begin(), head.end(), d.begin());
  std::array<std::byte, 1500> reply{};
  const auto res = r.ep->receive(d, addr(1, 1), r.now, reply);
  REQUIRE(res.reply > 0);
  header h;
  REQUIRE(parse_header(std::span(reply.data(), res.reply), 0, h) == header_status::ok);
  CHECK(h.type == packet_type::version_negotiation);
  CHECK(same(h.dcid, hex("0506")));
  CHECK(same(h.scid, hex("01020304")));
  // It lists version 1.
  bool v1 = false;
  for (std::size_t i = 0; i + 4 <= h.versions.size(); i += 4)
    v1 |= h.versions[i] == std::byte{0} && h.versions[i + 3] == std::byte{1};
  CHECK(v1);
  // Not for a small datagram (no amplification), and never for a Version Negotiation.
  CHECK_EQ(r.ep->receive(std::span(d.data(), 1199), addr(1, 1), r.now, reply).reply, 0u);
  CHECK_EQ(r.ep->statistics().version_negotiations, 1u);
  auto vn =
      std::vector<std::byte>(reply.begin(), reply.begin() + static_cast<std::ptrdiff_t>(res.reply));
  vn.resize(1200);
  CHECK_EQ(r.ep->receive(vn, addr(1, 1), r.now, reply).reply, 0u);
}

TEST_CASE("quic endpoint: stateless resets are smaller than their trigger and rate limited") {
  rig r(false, 3);
  std::array<std::byte, 1500> reply{};
  // A short header packet for a connection we do not have.
  std::vector<std::byte> d(60, std::byte{0x5a});
  d[0] = std::byte{0x41};
  const auto res = r.ep->receive(d, addr(1, 1), r.now, reply);
  REQUIRE(res.reply > 0);
  CHECK(res.reply < d.size());
  CHECK(res.reply >= 21);
  CHECK_EQ(static_cast<int>(reply[0]) & 0xc0, 0x40);
  // The token is the one the connection would have given for that CID.
  std::array<std::byte, 16> token{};
  stateless_reset_token(r.key, std::span(d.data() + 1, 8), token);
  CHECK(same(std::span(reply.data() + res.reply - 16, 16), token));
  // A trigger of 21 bytes or less gets none (a reset must be smaller, and at least 21).
  CHECK_EQ(r.ep->receive(std::span(d.data(), 21), addr(1, 1), r.now, reply).reply, 0u);
  // At most 3 per window.
  CHECK(r.ep->receive(d, addr(1, 1), r.now, reply).reply > 0);
  CHECK(r.ep->receive(d, addr(1, 1), r.now, reply).reply > 0);
  CHECK_EQ(r.ep->receive(d, addr(1, 1), r.now, reply).reply, 0u);
  CHECK(r.ep->statistics().resets_limited >= 2);
  // The next window allows more.
  r.now = r.now + time::milliseconds(150);
  CHECK(r.ep->receive(d, addr(1, 1), r.now, reply).reply > 0);
  // A reset answering a reset shrinks until it stops (10.3.3).
  std::vector<std::byte> loop(reply.begin(), reply.begin() + 40);
  std::size_t size = loop.size(), rounds = 0;
  rig r2(false, 1000);
  while (size > 0 && rounds < 100) {
    const auto x = r2.ep->receive(std::span(loop.data(), size), addr(1, 1), r2.now, reply);
    CHECK(x.reply < size);
    size = x.reply;
    ++rounds;
  }
  CHECK_EQ(size, 0u);
}

TEST_CASE("quic endpoint: Retry tokens bind the address, the IDs and the time") {
  rig r(true);
  const auto odcid = hex("0102030405060708");
  const auto scid = hex("a1a2a3a4a5a6a7a8");
  std::array<std::byte, 64> tok{};
  const std::size_t n = r.ep->make_token(addr(1, 1), odcid, scid, r.now, tok);
  REQUIRE(n > 0);
  const std::span<const std::byte> t(tok.data(), n);
  connection_id got;
  CHECK(r.ep->check_token(t, addr(1, 1), scid, r.now + time::seconds(1), got));
  CHECK(got == std::span<const std::byte>(odcid));
  CHECK(!r.ep->check_token(t, addr(1, 2), scid, r.now, got));                     // another port
  CHECK(!r.ep->check_token(t, addr(1, 1), odcid, r.now, got));                    // another SCID
  CHECK(!r.ep->check_token(t, addr(1, 1), scid, r.now + time::seconds(11), got)); // expired
  CHECK(!r.ep->check_token(t, addr(1, 1), scid, r.now - time::seconds(1), got));  // future
  auto bad = std::vector<std::byte>(t.begin(), t.end());
  bad[3] ^= std::byte{1};
  CHECK(!r.ep->check_token(bad, addr(1, 1), scid, r.now, got));
  CHECK(!r.ep->check_token(t.first(n - 1), addr(1, 1), scid, r.now, got));
}

TEST_CASE("quic endpoint: a Retry first, then the token is required and checked") {
  rig r(true);
  client_side a(31);
  auto d = a.first(r.now);
  std::array<std::byte, 1500> reply{};
  const auto res = r.ep->receive(d, addr(1, 1), r.now, reply);
  REQUIRE(res.reply > 0);
  CHECK(res.conn == nullptr);
  header h;
  REQUIRE(parse_header(std::span(reply.data(), res.reply), 0, h) == header_status::ok);
  CHECK(h.type == packet_type::retry);
  CHECK(verify_retry(std::span(reply.data(), res.reply), a.c.original_dcid()));
  // The client takes it and sends its Initial again with the token.
  a.c.receive(std::span(reply.data(), res.reply), addr(2, 443), 0, r.now);
  const auto d2 = a.c.send(a.out, r.now);
  REQUIRE(d2.size >= 1200);
  // From another address the token fails and the datagram is dropped.
  std::vector<std::byte> copy(a.out.begin(), a.out.begin() + static_cast<std::ptrdiff_t>(d2.size));
  auto other = copy;
  CHECK(r.ep->receive(other, addr(1, 9), r.now, reply).conn == nullptr);
  CHECK_EQ(r.ep->statistics().invalid_tokens, 1u);
  const auto ok = r.ep->receive(copy, addr(1, 1), r.now, reply);
  CHECK(ok.accepted);
  CHECK(r.c1.address_validated());
}

TEST_CASE("quic endpoint: a spoofed Initial cannot hold the only slot (Retry when full)") {
  // Review P11Q-2's repro: one slot, one client Initial from a spoofed address, then a
  // real client. With no free slot, a client without a token gets a Retry; one with a
  // valid token takes the slot of a handshake whose address was never validated.
  harness h;
  auto as = std::make_unique<storage>();
  connection attacker(as->memory());
  fake_tls atls({.side = role::client, .seed = 9});
  REQUIRE(attacker.connect(*h.ccfg, atls, h.server_addr, h.now));
  std::array<std::byte, 1500> out{};
  const auto d = attacker.send(out, h.now);
  std::array<std::byte, 1500> reply{};
  const auto r = h.ep->receive(std::span(out.data(), d.size), addr(77, 1234), h.now, reply);
  REQUIRE(r.accepted);
  h.now += endpoint::unproven_for;
  REQUIRE(h.start());
  const instant t0 = h.now;
  REQUIRE(h.run_until([&] { return h.client.handshake_confirmed(); }, time::seconds(5)));
  CHECK(h.now - t0 < time::seconds(1));
  CHECK_EQ(h.ep->statistics().retries, 1u);
  CHECK_EQ(h.ep->statistics().evicted, 1u);
  CHECK(h.client.peer_parameters().has_retry_scid);
  // An established connection is never evicted: another client now gets a Retry and,
  // with its token, a refusal.
  auto bs = std::make_unique<storage>();
  connection b(bs->memory());
  fake_tls btls({.side = role::client, .seed = 10});
  REQUIRE(b.connect(*h.ccfg, btls, h.server_addr, h.now));
  auto db = b.send(out, h.now);
  auto rb = h.ep->receive(std::span(out.data(), db.size), addr(78, 1), h.now, reply);
  REQUIRE(rb.reply > 0);
  b.receive(std::span(reply.data(), rb.reply), h.server_addr, 0, h.now);
  db = b.send(out, h.now);
  rb = h.ep->receive(std::span(out.data(), db.size), addr(78, 1), h.now, reply);
  CHECK(rb.conn == nullptr);
  CHECK(!rb.accepted);
  CHECK_EQ(h.ep->statistics().refused, 1u);
  CHECK(h.server.state() == conn_state::established);
  // The refusal is CONNECTION_REFUSED (5.2.2), which ends the client's attempt at once.
  REQUIRE(rb.reply > 0);
  CHECK(rb.reply <= 3 * db.size);
  b.receive(std::span(reply.data(), rb.reply), h.server_addr, 0, h.now);
  CHECK(b.state() == conn_state::draining);
  CHECK_EQ(b.close_reason().code, static_cast<std::uint64_t>(transport_error::connection_refused));
}

TEST_CASE("quic endpoint: retry_reserve sends Retry before the slots run out") {
  rig r(false, 16, 1); // Retry when at most one slot is free
  client_side a(41), b(42);
  std::array<std::byte, 1500> reply{};
  auto da = a.first(r.now);
  CHECK(r.ep->receive(da, addr(1, 1), r.now, reply).accepted); // two free: accepted
  auto db = b.first(r.now);
  const auto rb = r.ep->receive(db, addr(1, 2), r.now, reply); // one free: Retry
  CHECK(rb.conn == nullptr);
  REQUIRE(rb.reply > 0);
  header h;
  REQUIRE(parse_header(std::span(reply.data(), rb.reply), 0, h) == header_status::ok);
  CHECK(h.type == packet_type::retry);
  b.c.receive(std::span(reply.data(), rb.reply), addr(2, 443), 0, r.now);
  const auto d2 = b.c.send(b.out, r.now);
  const auto ok = r.ep->receive(std::span(b.out.data(), d2.size), addr(1, 2), r.now, reply);
  CHECK(ok.accepted);
  CHECK(r.c2.address_validated());
}

namespace {

// `c` comes from `from` when no slot is free: a Retry, then its Initial with the token.
// `no_entropy`: then the server has no random numbers any more.
endpoint::outcome come_with_token(rig& r, client_side& c, const path_address& from,
                                  bool no_entropy = false) {
  auto first = c.first(r.now);
  std::array<std::byte, 1500> reply{};
  const auto retry = r.ep->receive(first, from, r.now, reply);
  REQUIRE(retry.reply > 0);
  c.c.receive(std::span(reply).first(retry.reply), addr(2, 443), 0, r.now);
  const auto d = c.c.send(c.out, r.now);
  r.ent.stopped = no_entropy;
  return r.ep->receive(std::span(c.out).first(d.size), from, r.now, reply);
}

} // namespace

TEST_CASE("quic endpoint: a validated client takes the slot of the oldest unproven handshake") {
  rig r;
  std::array<std::byte, 1500> reply{};
  client_side older(21), newer(22), third(23), fourth(24);
  auto d = older.first(r.now);
  const connection* const oldest = r.ep->receive(d, addr(11, 1), r.now, reply).conn;
  d = newer.first(r.now);
  const connection* const next = r.ep->receive(d, addr(12, 1), r.now, reply).conn;
  REQUIRE(oldest != nullptr);
  REQUIRE(next != nullptr);
  r.now += endpoint::unproven_for;
  const auto took = come_with_token(r, third, addr(13, 1));
  REQUIRE(took.accepted);
  CHECK(took.conn == oldest);
  const auto after = come_with_token(r, fourth, addr(14, 1)); // the third one's is proven
  REQUIRE(after.accepted);
  CHECK(after.conn == next);
  CHECK(r.ep->consistent());
}

TEST_CASE("quic endpoint: a handshake a round trip old is not taken for a forged one, and who "
          "wanted its slot comes again") {
  for (const bool memory : {false, true}) { // what is short: slots, or memory for a handshake
    rig r(false, 16, 0, memory ? 1 : 2);
    std::array<std::byte, 1500> reply{};
    client_side forged(21), honest(22), real(23);
    auto d = memory ? honest.first(r.now) : forged.first(r.now);
    REQUIRE(r.ep->receive(d, addr(11, 1), r.now, reply).accepted);
    connection* its = memory ? &r.c1 : nullptr;
    r.now += time::milliseconds(1);
    if (!memory) {
      d = honest.first(r.now);
      its = r.ep->receive(d, addr(12, 1), r.now, reply).conn;
      REQUIRE(its != nullptr);
    }
    // All are young at the last instant before the time is up.
    r.now += endpoint::unproven_for - time::milliseconds(2);
    const auto early = come_with_token(r, real, addr(13, 1));
    CHECK(early.conn == nullptr);
    CHECK_EQ(early.reply, 0u); // not a refusal, which would end its attempt
    CHECK_EQ(r.ep->statistics().put_off, 1u);
    CHECK_EQ(r.ep->statistics().refused, 0u);
    CHECK_EQ(r.ep->statistics().evicted, 0u);
    CHECK(its->state() == conn_state::handshaking);
    // Its client sends the Initial again by itself, and by then the forged one is old enough.
    r.now = real.c.next_timeout();
    real.c.on_timeout(r.now);
    const auto again = real.c.send(real.out, r.now);
    REQUIRE(again.size != 0);
    const auto took =
        r.ep->receive(std::span(real.out).first(again.size), addr(13, 1), r.now, reply);
    CHECK(took.accepted);
    CHECK_EQ(r.ep->statistics().evicted, 1u);
    CHECK(r.ep->consistent());
  }
}

TEST_CASE("quic endpoint: with slots free and no memory for a handshake the same rule holds") {
  rig r(false, 16, 0, 1); // two slots, one session at a time
  std::array<std::byte, 1500> reply{};
  client_side forged(21), another(22), real(23), late(24);
  auto d = forged.first(r.now);
  REQUIRE(r.ep->receive(d, addr(11, 1), r.now, reply).accepted);
  d = another.first(r.now);
  const auto asked = r.ep->receive(d, addr(12, 1), r.now, reply);
  CHECK(!asked.accepted);
  header h;
  REQUIRE(parse_header(std::span(reply).first(asked.reply), 0, h) == header_status::ok);
  CHECK(h.type == packet_type::retry);
  CHECK_EQ(r.ep->in_use(), 1u);
  r.now += endpoint::unproven_for;
  const auto took = come_with_token(r, real, addr(13, 1));
  REQUIRE(took.accepted);
  CHECK(took.conn->address_validated());
  CHECK_EQ(r.ep->statistics().evicted, 1u);
  CHECK_EQ(r.ep->statistics().retries, 2u);
  CHECK_EQ(r.ep->in_use(), 1u); // the unproven one's memory is what it has
  CHECK(!come_with_token(r, late, addr(14, 1)).accepted); // nobody unproven is left
  CHECK_EQ(r.ep->statistics().refused, 1u);
  CHECK(took.conn->state() == conn_state::handshaking);
  CHECK(r.ep->consistent());
}

TEST_CASE("quic endpoint: a handshake that fails for want of anything but memory ends no other") {
  rig r(false, 16, 1); // two slots, and with one free the address has to be proven
  std::array<std::byte, 1500> reply{};
  client_side waits(21), real(22);
  auto d = waits.first(r.now);
  const auto first = r.ep->receive(d, addr(11, 1), r.now, reply);
  REQUIRE(first.accepted);
  CHECK(!come_with_token(r, real, addr(12, 1), true).accepted);
  CHECK_EQ(r.ep->statistics().evicted, 0u);
  CHECK_EQ(r.ep->statistics().refused, 1u);
  CHECK(first.conn->state() == conn_state::handshaking);
  CHECK(r.ep->consistent());
}

TEST_CASE("quic endpoint: a datagram that lifts the anti-amplification limit arms the loss timer "
          "(RFC 9002 A.6)") {
  // The smallest flight that takes the whole limit: nothing of it waits to be sent.
  constexpr std::size_t limit = 3 * 1200;
  bool tried = false;
  for (std::size_t padding = 2800; padding < 3600 && !tried; padding += 16) {
    rig r;
    r.t1 = fake_tls({.side = role::server, .seed = 7, .padding = padding});
    std::array<std::byte, 1500> reply{}, out{};
    client_side client(21);
    auto d = client.first(r.now);
    header h;
    REQUIRE(parse_header(d, 0, h) == header_status::ok);
    packet_key read, write;
    initial_keys(h.dcid, role::client, read, write);
    REQUIRE(d.size() == 1200);
    connection* const server = r.ep->receive(d, addr(11, 1), r.now, reply).conn;
    REQUIRE(server != nullptr);
    while (server->send(out, r.now).size != 0) { // all of it is lost but the first packet
    }
    if (server->statistics().bytes_sent + 64 <= limit)
      continue;
    tried = true;
    const instant sent = r.now;
    CHECK(server->next_timeout() >= sent + time::seconds(10)); // no probe could go
    r.now = sent + time::milliseconds(50);
    // The client's Initial that acknowledges the ServerHello, and asks for no answer.
    auto ack = seal_packet(write, packet_type::initial, h.dcid, h.scid, 1, hex("0200000000"), 1200);
    CHECK(r.ep->receive(ack, addr(11, 1), r.now, reply).conn == server);
    CHECK(!server->address_validated());
    CHECK(server->send(out, r.now).size == 0); // there is nothing new
    const instant due = server->next_timeout();
    CHECK(due <= sent + time::seconds(1));
    server->on_timeout(std::max(due, r.now));
    CHECK(server->send(out, std::max(due, r.now)).size != 0); // the lost packets' bytes again
  }
  CHECK(tried);
}

TEST_CASE("quic endpoint: a handshake that has had a Handshake packet, though no Finished, "
          "keeps its slot") {
  rig r;
  r.t1 = fake_tls({.side = role::server, .seed = 7, .padding = 2400}); // a flight of several
  std::array<std::byte, 1500> reply{}, out{};
  client_side slow(21), forged(22), third(23), fourth(24);
  auto d = slow.first(r.now);
  connection* const proven = r.ep->receive(d, addr(11, 1), r.now, reply).conn;
  REQUIRE(proven == &r.c1);
  const auto part = proven->send(out, r.now); // the rest of the flight is lost
  slow.c.receive(std::span(out).first(part.size), addr(2, 443), 0, r.now);
  REQUIRE(slow.c.state() == conn_state::handshaking);
  CHECK(!proven->address_validated());
  for (std::size_t n = 0; (n = slow.c.send(slow.out, r.now).size) != 0;)
    (void)r.ep->receive(std::span(slow.out).first(n), addr(11, 1), r.now, reply);
  REQUIRE(proven->state() == conn_state::handshaking);
  REQUIRE(proven->address_validated());
  CHECK(r.ep->consistent());
  d = forged.first(r.now);
  REQUIRE(r.ep->receive(d, addr(12, 1), r.now, reply).accepted);
  r.now += endpoint::unproven_for;
  const auto took = come_with_token(r, third, addr(13, 1));
  REQUIRE(took.accepted);
  CHECK(took.conn == &r.c2);
  CHECK(!come_with_token(r, fourth, addr(14, 1)).accepted); // both are proven
  CHECK(proven->state() == conn_state::handshaking);
}

TEST_CASE("quic endpoint: a client Initial DCID under 8 bytes starts nothing (7.2)") {
  rig r;
  for (const char* dcid : {"", "01", "01020304050607"}) {
    packet_key rd, wr;
    const auto id = hex(dcid);
    initial_keys(id, role::client, rd, wr);
    auto d = seal_packet(wr, packet_type::initial, id, hex("aabbccdd"), 0, hex("01"), 1200);
    std::array<std::byte, 1500> reply{};
    const auto res = r.ep->receive(d, addr(1, 1), r.now, reply);
    CHECK(res.conn == nullptr);
    CHECK_EQ(res.reply, 0u);
  }
  CHECK_EQ(r.ep->statistics().short_initials, 3u);
  CHECK(r.c1.state() == conn_state::idle);
  CHECK(r.c2.state() == conn_state::idle);
  // Eight bytes is enough.
  packet_key rd, wr;
  const auto id = hex("0102030405060708");
  initial_keys(id, role::client, rd, wr);
  auto d = seal_packet(wr, packet_type::initial, id, hex("aabbccdd"), 0, hex("01"), 1200);
  std::array<std::byte, 1500> reply{};
  CHECK(r.ep->receive(d, addr(1, 1), r.now, reply).accepted);
}

TEST_CASE("quic handshake: one that stalls ends at the handshake timeout, not the idle timeout") {
  // Review P11Q-2, P11Q-33: an Initial from an address that never answers (or a peer that
  // stops mid-handshake) holds its slot only until handshake_timeout.
  harness h;
  h.scfg->handshake_timeout = time::seconds(3);
  h.ccfg->handshake_timeout = time::seconds(4);
  h.reconfigure_server();
  int client_datagrams = 0;
  h.tap = [&](dir d, std::vector<std::byte>&) {
    return d == dir::to_server ? ++client_datagrams == 1 : false; // nothing else arrives
  };
  REQUIRE(h.start());
  const instant t0 = h.now;
  REQUIRE(h.run_until([&] { return h.server.state() == conn_state::closed; }, time::seconds(20)));
  CHECK(h.server.close_reason().handshake_timeout);
  CHECK(!h.server.close_reason().idle);
  CHECK(h.now - t0 >= time::seconds(3));
  CHECK(h.now - t0 < time::seconds(4));
  REQUIRE(h.run_until([&] { return h.client.state() == conn_state::closed; }, time::seconds(20)));
  CHECK(h.client.close_reason().handshake_timeout);
  CHECK(h.now - t0 < time::seconds(5));
  // The default is well under the idle timeout.
  const config defaults{.entropy = random::entropy_ref(h.ent), .static_key = h.key};
  CHECK(defaults.handshake_timeout * 2 < defaults.idle_timeout);
}

namespace {

// A second client for the harness's one slot: through the Retry a full endpoint sends,
// then with its token. Returns whether the endpoint accepted it.
struct newcomer {
  std::unique_ptr<storage> st = std::make_unique<storage>();
  connection c{st->memory()};
  fake_tls tls{{.side = role::client, .seed = 10}};
  std::array<std::byte, 1500> out{}, reply{};
  bool arrive(harness& h, const path_address& from) {
    REQUIRE(c.connect(*h.ccfg, tls, h.server_addr, h.now));
    auto d = c.send(out, h.now);
    auto r = h.ep->receive(std::span(out.data(), d.size), from, h.now, reply);
    REQUIRE(r.reply > 0); // the Retry: no slot is free
    c.receive(std::span(reply.data(), r.reply), h.server_addr, 0, h.now);
    d = c.send(out, h.now);
    return h.ep->receive(std::span(out.data(), d.size), from, h.now, reply).accepted;
  }
};

// A datagram the established client sends: one byte on a new stream.
std::vector<std::byte> client_datagram(harness& h) {
  auto id = h.client.open_stream(stream_kind::bidi);
  REQUIRE(id.has_value());
  const std::byte one[1] = {std::byte{1}};
  REQUIRE(h.client.write(*id, one, io::write_option::flush).has_value());
  std::array<std::byte, 1500> out{};
  const auto d = h.client.send(out, h.now);
  REQUIRE(d.size > 0);
  return {out.begin(), out.begin() + static_cast<std::ptrdiff_t>(d.size)};
}

// The endpoint's answer to `d` from `from`.
std::vector<std::byte> answer(harness& h, std::span<std::byte> d, const path_address& from) {
  std::array<std::byte, 1500> reply{};
  const auto r = h.ep->receive(d, from, h.now, reply);
  return {reply.begin(), reply.begin() + static_cast<std::ptrdiff_t>(r.reply)};
}

} // namespace

TEST_CASE("quic endpoint: a closing connection's slot goes to a client; its record answers") {
  // 10.2.1: a closing connection needs only its IDs and its CONNECTION_CLOSE. With the
  // only slot closing, a new client takes it, and the old peer still gets the close.
  harness h;
  closed_connection records[1];
  h.reconfigure_server(false, records);
  REQUIRE(h.handshake());
  h.server.close(0x42); // closing, its CONNECTION_CLOSE not yet sent
  REQUIRE(h.server.state() == conn_state::closing);
  newcomer b;
  CHECK(b.arrive(h, addr(78, 1)));
  CHECK_EQ(h.ep->statistics().retired, 1u);
  CHECK(h.server.state() == conn_state::handshaking); // the slot holds b's connection
  auto d = client_datagram(h);
  // From another address: discarded (10.2.1).
  CHECK(answer(h, d, addr(9, 9)).empty());
  auto close = answer(h, d, h.client_addr[0]);
  REQUIRE(!close.empty());
  CHECK_EQ(h.ep->statistics().closed_replies, 1u);
  // The old client reads it: the close it was owed, with its code.
  h.client.receive(close, h.server_addr, 0, h.now);
  CHECK(h.client.state() == conn_state::draining);
  CHECK(h.client.close_reason().app);
  CHECK_EQ(h.client.close_reason().code, 0x42u);
}

TEST_CASE("quic endpoint: a record answers the 1st, 2nd and 4th datagram, within 3x") {
  harness h;
  closed_connection records[1];
  h.reconfigure_server(false, records);
  REQUIRE(h.handshake());
  const std::string_view why = "a reason of some forty bytes, sent back";
  h.server.close(0x42, std::as_bytes(std::span(why)));
  std::array<std::byte, 1500> lost{}; // its first CONNECTION_CLOSE, sent and lost
  REQUIRE(h.server.send(lost, h.now).size > 0);
  newcomer b;
  REQUIRE(b.arrive(h, addr(78, 1)));
  auto d = client_datagram(h);
  // Bytes the client's datagram starts with: a short header naming the old connection.
  std::vector<std::byte> tiny(d.begin(), d.begin() + 12);
  // 12 bytes allow 36 back, less than the close with its reason: nothing (10.2.1's limit
  // without keys).
  CHECK(records[0].size > 3 * tiny.size());
  CHECK(answer(h, tiny, h.client_addr[0]).empty());
  std::vector<std::size_t> sizes;
  for (int i = 0; i < 4; ++i)
    sizes.push_back(answer(h, d, h.client_addr[0]).size());
  // Datagrams 2 to 5: the 2nd and the 4th are answered, the 3rd and 5th not.
  CHECK(sizes[0] == records[0].size);
  CHECK_EQ(sizes[1], 0u);
  CHECK(sizes[2] == records[0].size);
  CHECK_EQ(sizes[3], 0u);
  CHECK_EQ(h.ep->statistics().closed_replies, 2u);
}

TEST_CASE("quic endpoint: a record ends with the closing period, then resets answer") {
  harness h;
  closed_connection records[1];
  h.reconfigure_server(false, records);
  REQUIRE(h.handshake());
  h.server.close(0x42);
  newcomer b;
  REQUIRE(b.arrive(h, addr(78, 1)));
  auto d = client_datagram(h);
  h.now = records[0].until; // the period is over: the record is free again
  CHECK(answer(h, d, h.client_addr[0]).size() < d.size()); // a stateless reset
  CHECK_EQ(h.ep->statistics().stateless_resets, 1u);
  CHECK_EQ(h.ep->statistics().closed_replies, 0u);
}

TEST_CASE("quic endpoint: a draining connection's record sends nothing (10.2.2)") {
  harness h;
  closed_connection records[1];
  h.reconfigure_server(false, records);
  REQUIRE(h.handshake());
  auto d = client_datagram(h); // held back: it names the connection, delivered at the end
  h.client.close(7);
  REQUIRE(h.run_until([&] { return h.server.state() == conn_state::draining; }));
  newcomer b;
  CHECK(b.arrive(h, addr(78, 1)));
  CHECK_EQ(h.ep->statistics().retired, 1u);
  CHECK_EQ(records[0].size, 0u);
  CHECK(answer(h, d, h.client_addr[0]).empty());
  CHECK_EQ(h.ep->statistics().closed_replies, 0u);
  CHECK(h.server.state() == conn_state::handshaking); // nor did it reach b's connection
}

TEST_CASE("quic endpoint: without records a closing connection keeps its slot") {
  harness h;
  REQUIRE(h.handshake());
  h.server.close(0x42);
  newcomer b;
  CHECK(!b.arrive(h, addr(78, 1)));
  CHECK_EQ(h.ep->statistics().refused, 1u);
  CHECK_EQ(h.ep->statistics().retired, 0u);
  CHECK(h.server.state() == conn_state::closing);
}

TEST_CASE("quic endpoint: the receive buffers' size is advertised, under a configured limit, "
          "within the send size and 65527") {
  struct trial {
    std::size_t configured, buffers, advertised;
  };
  // The send size is 1200; each bound at its last value inside and its first outside.
  for (const trial t :
       {trial{0, 2048, 2048}, trial{1500, 2048, 1500}, trial{4000, 2048, 2048},
        trial{2048, 2048, 2048}, trial{0, 1199, 1200}, trial{0, 1200, 1200}, trial{0, 1201, 1201},
        trial{0, 65527, 65527}, trial{0, 65528, 65527}, trial{0, 70000, 65527}}) {
    harness h;
    REQUIRE(h.scfg->max_datagram_size == 1200);
    h.scfg->max_udp_payload_size = t.configured;
    h.reconfigure_server();
    h.ep->limit_receive(t.buffers);
    REQUIRE(h.handshake());
    CHECK_EQ(h.client.peer_parameters().max_udp_payload_size, t.advertised);
  }
}
