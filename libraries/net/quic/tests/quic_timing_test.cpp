// Timing on the virtual clock (RFC 9000 10, 13.2; RFC 9001 5.4.2; RFC 9002 5, 6): when
// ACKs go and what their delay field says, which acknowledgements give an RTT sample,
// a time-threshold loss, the PTO's backoff and its reset, the idle timer's restarts and
// the keep-alive PING, CONNECTION_CLOSE past a full window and its repeats while closing.
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "peer.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;

namespace {

constexpr duration latency = time::milliseconds(10); // link_config's default, each way

// Every datagram both ways with the time it left and its opened 1-RTT packets; `lose`
// picks the ones lost.
struct timeline {
  struct entry {
    dir way;
    instant at;
    std::size_t size;
    std::vector<opened_packet> packets;
    bool lost = false;
  };
  sniffer up, down;
  std::vector<entry> all;
  std::function<bool(const entry&)> lose;

  template <class E>
  explicit timeline(E& e) : up(sniff(e, dir::to_server)), down(sniff(e, dir::to_client)) {
    e.h.tap = [this, &e](dir d, std::vector<std::byte>& b) {
      auto& s = d == dir::to_server ? up : down;
      const std::size_t before = s.packets.size();
      (void)s(d, b);
      entry x{d,
              e.h.now,
              b.size(),
              {s.packets.begin() + static_cast<std::ptrdiff_t>(before), s.packets.end()}};
      x.lost = lose && lose(x);
      all.push_back(std::move(x));
      return !all.back().lost;
    };
  }
  timeline(const timeline&) = delete;
  timeline& operator=(const timeline&) = delete;

  // The first datagram `way` at or after `from` with a frame for which `match` holds.
  template <class F>
  const entry* first(dir way, instant from, F match) const {
    for (const auto& x : all)
      if (x.way == way && x.at >= from)
        for (const auto& p : x.packets)
          for (const auto& f : p.frames())
            if (match(f, p))
              return &x;
    return nullptr;
  }
};

bool acks(const frame& f, std::uint64_t pn) {
  if (f.type != frame_type::ack && f.type != frame_type::ack_ecn)
    return false;
  bool hit = false;
  f.acks.for_each([&](std::uint64_t lo, std::uint64_t hi) {
    hit |= pn >= lo && pn <= hi;
    return !hit;
  });
  return hit;
}

bool eliciting(const opened_packet& p) {
  for (const auto& f : p.frames())
    if (is_ack_eliciting(f.type))
      return true;
  return false;
}

// What the server sends now, opened (it does not reach the client).
template <class E>
std::vector<opened_packet> drain(E& e) {
  auto ev = app_eavesdropper_for_server(e);
  std::vector<opened_packet> out;
  std::array<std::byte, 1500> buf{};
  for (int i = 0; i < 16; ++i) {
    const auto d = e.h.server.send(buf, e.h.now);
    if (d.size == 0)
      break;
    for (auto& p : ev.open(std::span(buf.data(), d.size)))
      out.push_back(std::move(p));
  }
  return out;
}

bool acked(const std::vector<opened_packet>& ps, std::uint64_t pn) {
  for (const auto& p : ps)
    for (const auto& f : p.frames())
      if (acks(f, pn))
        return true;
  return false;
}

std::vector<std::byte> ack_of(std::uint64_t pn) {
  const std::uint64_t r[] = {pn, pn};
  return frames([&](writer& w) { write_ack(w, 0, r); });
}

void idle_one_second(harness& h) {
  h.ccfg->idle_timeout = time::seconds(1);
  h.scfg->idle_timeout = time::seconds(1);
  h.reconfigure_server();
}

} // namespace

TEST_CASE("quic ack timing: an in-order ack-eliciting packet is acknowledged max_ack_delay "
          "after it arrives, its ACK Delay scaled by ack_delay_exponent (13.2.1, 19.3)") {
  for (const auto& [delay, exponent] : {std::pair{time::milliseconds(25), std::uint8_t{3}},
                                        std::pair{time::milliseconds(5), std::uint8_t{6}}}) {
    established<> peers({}, [&](harness& h) {
      h.scfg->max_ack_delay = delay;
      h.scfg->ack_delay_exponent = exponent;
      h.reconfigure_server();
    });
    timeline t(peers);
    const instant from = peers.h.now;
    REQUIRE(peers.h.client.write(0, hex("05"), io::flush).has_value());
    REQUIRE(peers.h.settle(time::milliseconds(200)));
    std::uint64_t pn = 0;
    const auto* sent = t.first(dir::to_server, from, [&](const frame& f, const opened_packet& p) {
      pn = p.pn;
      return f.type == frame_type::stream;
    });
    REQUIRE(sent != nullptr);
    frame ack{};
    const auto* answer = t.first(dir::to_client, from, [&](const frame& f, const opened_packet&) {
      ack = f;
      return acks(f, pn);
    });
    REQUIRE(answer != nullptr);
    CHECK_EQ((answer->at - sent->at).ns, (latency + delay).ns);
    CHECK_EQ(ack.ack_delay, static_cast<std::uint64_t>(delay.count_us()) >> exponent);
  }
}

TEST_CASE("quic ack timing: Initial and Handshake packets are acknowledged at once (13.2.1)") {
  harness h;
  struct sent {
    dir way;
    instant at;
    std::vector<std::byte> bytes;
  };
  std::vector<sent> log;
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    log.push_back({d, h.now, b});
    return true;
  };
  REQUIRE(h.handshake());
  // Each side's Initial and Handshake keys, to open what the other side sends.
  eavesdropper up, down;
  initial_keys(h.client.original_dcid(), role::client, down.keys[0], up.keys[0]);
  REQUIRE(
      up.keys[1].install(cipher_suite::aes128_gcm_sha256, h.ctls.secret(level::handshake, true)));
  REQUIRE(
      down.keys[1].install(cipher_suite::aes128_gcm_sha256, h.stls.secret(level::handshake, true)));
  struct packet {
    dir way;
    instant at;
    opened_packet p;
  };
  std::vector<packet> long_packets;
  for (const auto& x : log)
    for (auto& p : (x.way == dir::to_server ? up : down).open(x.bytes))
      if (p.type != packet_type::one_rtt)
        long_packets.push_back({x.way, x.at, std::move(p)});
  std::size_t checked = 0;
  for (const auto& sent_packet : long_packets) {
    if (!eliciting(sent_packet.p))
      continue;
    for (const auto& answer : long_packets) {
      if (answer.way == sent_packet.way || answer.p.type != sent_packet.p.type ||
          !acked({answer.p}, sent_packet.p.pn))
        continue;
      // The first acknowledgement of it leaves when it arrives.
      CHECK(answer.at == sent_packet.at + latency);
      ++checked;
      break;
    }
  }
  CHECK(checked >= 3u); // each side's Initial, the server's Handshake flight
}

TEST_CASE("quic ack timing: every second ack-eliciting packet and any out of order is "
          "acknowledged at once; others are not acknowledged alone (13.2.1, 13.2.2)") {
  established<> peers;
  const auto ping = hex("01");
  const auto padding = hex("0000");
  const std::uint64_t first = peers.pn;
  // Out of order (far past the largest received): at once.
  peers.to_server(ping);
  CHECK(acked(drain(peers), first));
  // In order, the first since that ACK: within max_ack_delay, and the deadline asks it.
  peers.to_server(ping);
  CHECK(drain(peers).empty());
  CHECK(peers.h.server.next_timeout() == peers.h.now + time::milliseconds(25));
  // The second: at once.
  peers.to_server(ping);
  const auto both = drain(peers);
  CHECK(acked(both, first + 1));
  CHECK(acked(both, first + 2));
  // Packets that are not ack-eliciting, in order or not, are not acknowledged alone...
  peers.to_server(padding);
  CHECK(drain(peers).empty());
  peers.pn = first + 10;
  peers.to_server(padding);
  CHECK(drain(peers).empty());
  CHECK(peers.h.server.next_timeout() > peers.h.now + time::milliseconds(25)); // no ACK owed
  // ...but with the next ACK.
  peers.pn = first + 12;
  peers.to_server(ping);
  const auto later = drain(peers);
  CHECK(acked(later, first + 3));
  CHECK(acked(later, first + 10));
  CHECK(acked(later, first + 12));
}

TEST_CASE("quic ack timing: an ACK of many ranges is cut to the room in the packet (13.2.3)") {
  established<> peers;
  const auto ping = hex("01");
  const std::uint64_t first = peers.pn;
  constexpr std::uint64_t packets = 40;
  for (std::uint64_t i = 0; i < packets; ++i) {
    peers.pn = first + 2 * i; // a gap before each
    peers.to_server(ping);
  }
  const std::uint64_t largest = first + 2 * (packets - 1);
  auto ev = app_eavesdropper_for_server(peers);
  std::array<std::byte, 1500> buf{};
  const auto small = peers.h.server.send(std::span(buf.data(), 80), peers.h.now);
  REQUIRE(small.size > 0u);
  CHECK(small.size <= 80u);
  const auto opened = ev.open(std::span(buf.data(), small.size));
  REQUIRE(opened.size() == 1u);
  std::uint64_t ranges = 0;
  for (const auto& f : opened[0].frames())
    if (f.type == frame_type::ack) {
      CHECK_EQ(f.acks.largest(), largest);
      ranges = f.acks.count();
    }
  CHECK(ranges >= 2u);
  CHECK(ranges < packets); // cut: all of them do not fit in 80 bytes
}

TEST_CASE("quic ack timing: the peer's ACK Delay is read with the peer's ack_delay_exponent "
          "(18.2, 19.3)") {
  established<> peers({}, [](harness& h) {
    h.scfg->ack_delay_exponent = 10;
    h.reconfigure_server();
  });
  const duration before = peers.h.client.rtt().smoothed();
  REQUIRE(before <= time::milliseconds(21));
  const auto packets = peers.h.client.statistics().packets_sent;
  REQUIRE(peers.h.client.write(0, hex("05"), io::flush).has_value());
  REQUIRE(peers.h.settle(time::milliseconds(200)));
  REQUIRE(peers.h.client.statistics().packets_sent > packets);
  // The server held its ACK 25 ms: the sample is 45 ms, less 24 << 10 microseconds.
  CHECK(peers.h.client.rtt().latest() == time::milliseconds(45));
  CHECK(peers.h.client.rtt().smoothed() < before + time::milliseconds(1));
}

TEST_CASE("quic rtt: a sample only when the largest acknowledged is new and ack-eliciting "
          "(RFC 9002 5.1)") {
  established<> peers;
  timeline t(peers);
  t.lose = [](const timeline::entry& x) { return x.way == dir::to_server; };
  auto& h = peers.h;
  // An ACK-only packet of the client's (it acknowledges an out-of-order PING at once).
  peers.to_client(hex("01"));
  REQUIRE(h.flush());
  REQUIRE(!t.up.packets.empty());
  const auto& ack_only = t.up.packets.back();
  REQUIRE(!eliciting(ack_only));
  const duration latest = h.client.rtt().latest();
  h.now = h.now + time::milliseconds(50);
  peers.to_client(ack_of(ack_only.pn));
  CHECK(h.client.rtt().latest() == latest);
  // An ack-eliciting one: a sample, of the time since it left.
  REQUIRE(h.client.write(0, hex("05"), io::flush).has_value());
  REQUIRE(h.flush());
  const auto data_pn = t.up.packets.back().pn;
  REQUIRE(eliciting(t.up.packets.back()));
  h.now = h.now + time::milliseconds(50);
  peers.to_client(ack_of(data_pn));
  CHECK(h.client.rtt().latest() == time::milliseconds(50));
  // The same largest again: no sample.
  h.now = h.now + time::milliseconds(50);
  peers.to_client(ack_of(data_pn));
  CHECK(h.client.rtt().latest() == time::milliseconds(50));
  CHECK(h.client.state() == conn_state::established);
}

namespace {

// An ACK of every packet number from `lo` to `hi`.
std::vector<std::byte> ack_of(std::uint64_t lo, std::uint64_t hi) {
  const std::uint64_t r[] = {hi, lo};
  return frames([&](writer& w) { write_ack(w, 0, r); });
}

// The client's data packet, left now, then `count` ACK-only packets (answers to PINGs),
// `step` apart; what the client sent, from the data packet on. The server hears none of
// it.
template <class E>
std::vector<opened_packet> data_then_ack_only(E& peers, timeline& t, std::size_t count,
                                              duration step) {
  auto& h = peers.h;
  const std::size_t from = t.up.packets.size();
  REQUIRE(h.client.write(0, hex("05"), io::flush).has_value());
  REQUIRE(h.flush());
  REQUIRE(t.up.packets.size() == from + 1);
  REQUIRE(eliciting(t.up.packets.back()));
  for (std::size_t sent = 0, rounds = 0; sent < count && rounds < 4 * count + 4; ++rounds) {
    h.now = h.now + step;
    const std::size_t before = t.up.packets.size();
    peers.to_client(hex("01"));
    peers.to_client(hex("01")); // a second ack-eliciting packet: acknowledged at once
    REQUIRE(h.flush());
    for (std::size_t i = before; i < t.up.packets.size(); ++i) {
      REQUIRE(!eliciting(t.up.packets[i]));
      ++sent;
    }
  }
  return {t.up.packets.begin() + static_cast<std::ptrdiff_t>(from), t.up.packets.end()};
}

} // namespace

TEST_CASE("quic rtt: an ACK whose largest is ACK-only gives a sample timed from it "
          "(RFC 9002 5.1)") {
  established<> peers;
  timeline t(peers);
  t.lose = [](const timeline::entry& x) { return x.way == dir::to_server; };
  auto& h = peers.h;
  const auto sent = data_then_ack_only(peers, t, 3, time::milliseconds(1));
  REQUIRE(sent.size() == 4u);
  // The data and the three ACK-only packets acknowledged together, the largest 30 ms
  // after it left: the sample is the largest's, not the data's.
  h.now = h.now + time::milliseconds(30);
  peers.to_client(ack_of(sent.front().pn, sent.back().pn));
  CHECK(h.client.rtt().latest() == time::milliseconds(30));
  CHECK_EQ(h.client.statistics().missed_rtt_samples, 0u);
  // An ACK-only packet acknowledged with nothing ack-eliciting newly acknowledged: none.
  const auto more = data_then_ack_only(peers, t, 1, time::milliseconds(1));
  REQUIRE(more.size() == 2u);
  h.now = h.now + time::milliseconds(20);
  peers.to_client(ack_of(more.back().pn, more.back().pn));
  CHECK(h.client.rtt().latest() == time::milliseconds(30));
  // The data then, with the largest the same ACK-only packet: not newly acknowledged.
  peers.to_client(ack_of(more.front().pn, more.back().pn));
  CHECK(h.client.rtt().latest() == time::milliseconds(30));
  CHECK_EQ(h.client.statistics().missed_rtt_samples, 0u); // no sample was due
  CHECK(h.client.state() == conn_state::established);
}

TEST_CASE("quic rtt: an ACK-only largest past what the connection keeps gives no sample, "
          "counted (RFC 9002 5.1)") {
  // The application space keeps as many ACK-only packets as it has sent-packet records
  // (storage's 64): of 66 after the data, the first two are gone, the third kept.
  for (const std::size_t largest : {2u, 3u}) {
    established<> peers;
    timeline t(peers);
    t.lose = [](const timeline::entry& x) { return x.way == dir::to_server; };
    auto& h = peers.h;
    const duration before = h.client.rtt().latest();
    const auto sent = data_then_ack_only(peers, t, 66, duration::zero());
    REQUIRE(sent.size() == 67u);
    const bool kept = largest == 3;
    if (kept) {
      // The second, gone, acknowledged with nothing ack-eliciting (and too close to the
      // data to make it lost): no sample 5.1 would take, none missed; the third stays.
      peers.to_client(ack_of(sent[2].pn, sent[2].pn));
      CHECK_EQ(h.client.statistics().missed_rtt_samples, 0u);
    }
    h.now = h.now + time::milliseconds(30);
    peers.to_client(ack_of(sent[0].pn, sent[largest].pn)); // the data, and ACK-only ones
    CHECK_EQ(h.client.statistics().missed_rtt_samples, kept ? 0u : 1u);
    if (kept)
      CHECK(h.client.rtt().latest() == time::milliseconds(30));
    else
      CHECK(h.client.rtt().latest() == before);
  }
}

TEST_CASE("quic recovery: a packet is lost by time when a later one is acknowledged, at "
          "9/8 of the RTT after it left (RFC 9002 6.1.2)") {
  established<> peers;
  timeline t(peers);
  auto& h = peers.h;
  const auto id = *h.client.open_stream(stream_kind::bidi);
  bool lose_next = true;
  t.lose = [&](const timeline::entry& x) {
    const bool lost = lose_next && x.way == dir::to_server;
    lose_next = lose_next && !lost;
    return lost;
  };
  REQUIRE(h.client.write(id, hex("0a"), io::flush).has_value());
  REQUIRE(h.flush());
  const instant first = h.now;
  REQUIRE(!lose_next);
  h.now = h.now + time::milliseconds(1);
  REQUIRE(h.client.write(id, hex("0b"), io::flush).has_value());
  const auto before = h.client.statistics();
  REQUIRE(h.run_until([&] { return h.client.statistics().lost_packets > before.lost_packets; },
                      time::seconds(1)));
  // Only one later packet was acknowledged (the packet threshold is three): the loss
  // timer declared it, 9/8 of the RTT after it left, after the ACK came (21 ms) and
  // before any PTO.
  CHECK(h.now - first == h.client.rtt().loss_delay());
  CHECK(h.now - first > time::milliseconds(21));
  CHECK_EQ(h.client.statistics().pto_count, before.pto_count);
  transfer got{h.client, h.server, id, {}};
  REQUIRE(h.run_until([&] {
    (void)got.pump();
    return got.got.size() == 2;
  }));
  CHECK(got.got == hex("0a0b"));
}

TEST_CASE("quic recovery: the PTO doubles while unanswered and starts again after an ACK "
          "(RFC 9002 6.2.1)") {
  established<> peers;
  timeline t(peers);
  auto& h = peers.h;
  bool dark = true;
  t.lose = [&](const timeline::entry& x) { return dark && x.way == dir::to_server; };
  const duration base = h.client.rtt().pto_base() + time::milliseconds(25);
  const instant start = h.now;
  REQUIRE(h.client.write(0, hex("05"), io::flush).has_value());
  std::vector<instant> sends;
  const auto sent_since = [&](instant from, std::size_t at) {
    std::vector<instant> out;
    for (std::size_t i = at; i < t.all.size(); ++i)
      if (t.all[i].way == dir::to_server && t.all[i].at >= from)
        out.push_back(t.all[i].at);
    return out;
  };
  REQUIRE(
      h.run_until([&] { return (sends = sent_since(start, 0)).size() >= 4; }, time::seconds(5)));
  CHECK_EQ((sends[1] - sends[0]).ns, base.ns);
  CHECK_EQ((sends[2] - sends[1]).ns, (base * 2).ns);
  CHECK_EQ((sends[3] - sends[2]).ns, (base * 4).ns);
  // An ACK gets through: the count starts again.
  dark = false;
  REQUIRE(h.settle(time::seconds(2)));
  dark = true;
  const duration again = h.client.rtt().pto_base() + time::milliseconds(25);
  const instant resume = h.now;
  const std::size_t seen = t.all.size();
  REQUIRE(h.client.write(0, hex("06"), io::flush).has_value());
  std::vector<instant> after;
  REQUIRE(h.run_until([&] { return (after = sent_since(resume, seen)).size() >= 2; },
                      time::seconds(5)));
  CHECK_EQ((after[1] - after[0]).ns, again.ns);
}

TEST_CASE("quic recovery: the second PTO in a row sends a stream's first bytes that are missing, "
          "which a peer always has room for") {
  established<> peers;
  timeline t(peers);
  auto& h = peers.h;
  // Of a flight only the second packet arrives, and nothing after it. So the first one is found
  // lost and sent again, and is younger than the third, whose bytes lie behind a gap: a peer that
  // can remember no more gaps drops those each time (buffer_ranges).
  std::size_t flight = 0;
  t.lose = [&](const timeline::entry& x) { return x.way == dir::to_server && ++flight != 2; };
  const auto id = *h.client.open_stream(stream_kind::uni);
  REQUIRE(h.client.write(id, pattern(6'000), io::flush).has_value());
  const auto before = h.client.statistics().pto_count;
  const auto first_offset = [&](std::uint64_t timeouts) {
    REQUIRE(h.run_until([&] { return h.client.statistics().pto_count == before + timeouts; },
                        time::seconds(5)));
    const std::size_t from = t.all.size();
    REQUIRE(h.flush());
    for (const auto& f : t.all.at(from).packets.at(0).frames())
      if (f.type == frame_type::stream)
        return f.offset;
    return ~std::uint64_t{0};
  };
  const std::uint64_t oldest = first_offset(1);
  CHECK(oldest > 2'000u); // the third packet's
  CHECK(oldest < 6'000u);
  CHECK_EQ(first_offset(2), 0u);
  CHECK_EQ(first_offset(3), 0u);
}

TEST_CASE("quic recovery: the second PTO in a row sends a short gap of a stream alone, without the "
          "bytes behind it, which a peer may have no room for") {
  established<> peers;
  timeline t(peers);
  auto& pair = peers.h;
  std::size_t flight = 0;
  t.lose = [&](const timeline::entry& x) { return x.way == dir::to_server && ++flight != 2; };
  const auto id =
      *pair.client.open_stream(stream_kind::bidi);       // no small ring with memory on demand
  for (const std::size_t octets : {100u, 50u, 3'000u}) { // the 50 arrive
    REQUIRE(pair.client.write(id, pattern(octets), io::flush).value_or(0) == octets);
    REQUIRE(pair.flush());
  }
  const auto before = pair.client.statistics().pto_count;
  REQUIRE(pair.run_until([&] { return pair.client.statistics().pto_count == before + 2; },
                         time::seconds(5)));
  const std::size_t from = t.all.size();
  REQUIRE(pair.flush());
  std::size_t pieces = 0;
  for (const auto& f : t.all.at(from).packets.at(0).frames())
    if (f.type == frame_type::stream) {
      ++pieces;
      CHECK_EQ(f.offset, 0u);
      CHECK_EQ(f.data.size(), 100u);
    }
  CHECK_EQ(pieces, 1u);
}

TEST_CASE("quic recovery: a stream whose oldest packet lies behind more gaps than its peer "
          "remembers goes on once the path is clean") {
  established<> peers;
  auto& pair = peers.h;
  bool arrives = true;
  pair.tap = [&](dir way, std::vector<std::byte>&) { return way == dir::to_client || arrives; };
  const auto id = *pair.client.open_stream(stream_kind::uni);
  const auto other = *pair.client.open_stream(stream_kind::uni);
  const auto put = [&](stream_id on, std::size_t octets, bool comes) { // in a datagram of its own
    arrives = comes;
    REQUIRE(pair.client.write(on, pattern(octets), io::flush).value_or(0) == octets);
    REQUIRE(pair.flush());
    arrives = false;
  };
  // Seven pieces arrive, with a gap before each, and nothing behind the last one: 300 octets, 240
  // and 300 in packets of their own.
  put(id, 1'100, false);
  put(id, 1'100, false);
  for (int i = 0; i < 7; ++i) {
    put(id, 50, true);
    put(id, i < 6 ? 100 : 300, false);
  }
  put(id, 240, false);
  put(other, 10, true);
  put(other, 10, true);
  put(id, 300, false);
  // The acknowledgement says by its distance that all before the 240 are lost. They go again, then
  // another stream's packet, which arrives, and then the 240, which are late enough by now.
  const auto& seen = pair.client.statistics();
  const std::uint64_t resent = seen.retransmitted_bytes;
  REQUIRE(pair.run_until([&] { return seen.retransmitted_bytes != resent; }, time::seconds(1)));
  put(other, 10, true);
  // That one's says that what went before it is lost again, which goes behind the 240.
  const auto timeouts = seen.pto_count;
  REQUIRE(pair.run_until([&] { return seen.pto_count == timeouts + 1; }, time::seconds(5)));
  REQUIRE(pair.flush());
  REQUIRE(pair.client.unacknowledged(id) == 3'990u); // none of it
  arrives = true;
  REQUIRE(pair.run_until([&] { return pair.client.unacknowledged(id) == 0; }, time::seconds(5)));
  CHECK(seen.pto_count <= timeouts + 3);
}

TEST_CASE("quic recovery: of a stream's first bytes only those go again that have been sent") {
  std::array<std::byte, 64> ring{};
  quic::detail::send_buffer bytes;
  bytes.reset(ring.data(), ring.size());
  REQUIRE(bytes.write(pattern(40)) == 40u);
  std::uint64_t offset = 0;
  std::size_t length = 0;
  bool again = false;
  REQUIRE(bytes.next_range(64, 20, offset, length, again));
  bytes.sent(offset, length, again);
  bytes.first_again(30);
  REQUIRE(bytes.next_range(64, 64, offset, length, again));
  CHECK(again);
  CHECK_EQ(offset, 0u);
  CHECK_EQ(length, 20u);
}

TEST_CASE("quic idle: the timer restarts on a packet received and on the first ack-eliciting "
          "send after one, not on later sends (10.1)") {
  established<> peers({}, idle_one_second);
  timeline t(peers);
  auto& h = peers.h;
  REQUIRE(h.settle(time::milliseconds(100)));
  // The server goes quiet for the client: nothing reaches it from now on.
  t.lose = [](const timeline::entry& x) { return x.way == dir::to_client; };
  h.now = h.now + time::milliseconds(300);
  const instant first_send = h.now;
  REQUIRE(h.client.write(0, hex("05"), io::flush).has_value());
  REQUIRE(h.flush());
  h.now = h.now + time::milliseconds(300);
  REQUIRE(h.client.write(0, hex("06"), io::flush).has_value());
  REQUIRE(h.run_until([&] { return h.client.state() == conn_state::closed; }, time::seconds(5)));
  CHECK(h.now == first_send + time::seconds(1));
  CHECK(h.client.close_reason().idle);
  // The server heard each of the client's packets: its timer runs from the last arrival.
  instant last_arrival{};
  for (const auto& x : t.all)
    if (x.way == dir::to_server)
      last_arrival = x.at + latency;
  REQUIRE(h.run_until([&] { return h.server.state() == conn_state::closed; }, time::seconds(5)));
  CHECK(h.now == last_arrival + time::seconds(1));
}

TEST_CASE("quic idle: a keep-alive PING keeps a quiet connection open (10.1.2)") {
  for (const bool keep_alive : {true, false}) {
    established<> peers({}, idle_one_second);
    auto& h = peers.h;
    const instant start = h.now;
    for (int i = 1; i <= 12 && h.client.state() == conn_state::established; ++i) {
      if (keep_alive)
        CHECK(h.client.ping());
      REQUIRE(h.settle(time::milliseconds(400)));
      h.now = std::max(h.now, start + time::milliseconds(400) * i);
    }
    if (keep_alive) {
      CHECK(h.client.state() == conn_state::established);
      CHECK(h.server.state() == conn_state::established);
    } else {
      CHECK(h.client.state() == conn_state::closed);
      CHECK(h.client.close_reason().idle);
    }
  }
  // Only an established connection pings.
  harness h;
  CHECK(!h.client.ping());
  REQUIRE(h.handshake());
  h.client.close(1);
  CHECK(!h.client.ping());
}

TEST_CASE("quic packets: a PING-only packet is long enough for the header protection sample "
          "(RFC 9001 5.4.2)") {
  established<> peers;
  timeline t(peers);
  const auto received = peers.h.server.statistics().packets_received;
  REQUIRE(peers.h.client.ping());
  REQUIRE(peers.h.flush());
  REQUIRE(!t.all.empty());
  const auto& x = t.all.back();
  REQUIRE(x.packets.size() == 1u);
  // A PING, and nothing else that elicits an ACK (an ACK of the server's may ride).
  bool ping = false, other = false;
  for (const auto& f : x.packets[0].frames()) {
    ping |= f.type == frame_type::ping;
    other |= f.type != frame_type::ping && is_ack_eliciting(f.type);
  }
  CHECK(ping);
  CHECK(!other);
  // The sample is 16 bytes, 4 past the packet number's start (1 + an 8-byte ID).
  CHECK(x.size >= 1u + 8 + 4 + 16);
  REQUIRE(peers.h.settle(time::milliseconds(50)));
  CHECK_EQ(peers.h.server.statistics().packets_received, received + 1);
}

TEST_CASE("quic closing: CONNECTION_CLOSE goes out with the congestion window full (10.2)") {
  established<> peers;
  timeline t(peers);
  auto& h = peers.h;
  t.lose = [](const timeline::entry& x) { return x.way == dir::to_server; };
  // Two streams' send rings hold more than the initial window.
  transfer one{h.client, h.server, *h.client.open_stream(stream_kind::uni), pattern(40'000)};
  transfer two{h.client, h.server, *h.client.open_stream(stream_kind::uni), pattern(40'000)};
  for (int i = 0; i < 50 && h.client.congestion().available() > 0; ++i) {
    (void)one.pump();
    (void)two.pump();
    (void)h.flush();
  }
  REQUIRE(h.client.congestion().available() == 0u);
  const std::size_t seen = t.all.size();
  h.client.close(9);
  REQUIRE(h.flush());
  bool closed = false;
  for (std::size_t i = seen; i < t.all.size(); ++i)
    for (const auto& p : t.all[i].packets)
      closed |= p.has(frame_type::connection_close_app);
  CHECK(closed);
}

TEST_CASE("quic closing: CONNECTION_CLOSE is repeated at the 1st, 2nd, 4th, 8th and 16th "
          "packet that arrives (10.2.1)") {
  established<> peers;
  timeline t(peers);
  auto& h = peers.h;
  h.client.close(9);
  REQUIRE(h.flush());
  std::vector<int> answered;
  for (int i = 1; i <= 16; ++i) {
    const std::size_t seen = t.all.size();
    peers.to_client(hex("01"));
    (void)h.flush();
    for (std::size_t j = seen; j < t.all.size(); ++j)
      if (t.all[j].way == dir::to_server)
        for (const auto& p : t.all[j].packets)
          if (p.has(frame_type::connection_close_app)) {
            answered.push_back(i);
            break;
          }
  }
  CHECK(answered == std::vector<int>({1, 2, 4, 8, 16}));
  CHECK(h.client.state() == conn_state::closing);
}

TEST_CASE("quic closing: a close after a quiet spell times its closing period from the "
          "driver's next turn, so its CONNECTION_CLOSE goes (10.2)") {
  established<> peers;
  timeline t(peers);
  auto& h = peers.h;
  REQUIRE(h.settle(time::milliseconds(100))); // acknowledgements done: nothing due
  const instant last_event = h.now;
  h.now += time::seconds(10); // quiet for far longer than three PTOs, within the idle timeout
  REQUIRE(h.client.next_timeout() > h.now); // only the idle timeout is armed
  h.client.close(9);
  // A driver's turn: a timer that is due fires, then what is owed is sent.
  if (h.client.next_timeout() <= h.now)
    h.client.on_timeout(h.now);
  REQUIRE(h.client.state() == conn_state::closing);
  const std::size_t seen = t.all.size();
  REQUIRE(h.flush());
  bool closed = false;
  for (std::size_t i = seen; i < t.all.size(); ++i)
    for (const auto& p : t.all[i].packets)
      closed |= t.all[i].way == dir::to_server && p.has(frame_type::connection_close_app);
  CHECK(closed);
  // The period runs from now, three PTOs, not from the last event before the quiet spell.
  const instant end = h.client.next_timeout();
  // Three PTOs: the estimator's base and the server's max_ack_delay (its default, 25 ms).
  const duration pto = h.client.rtt().pto_base() + time::milliseconds(25);
  CHECK(end - h.now == pto * 3);
  CHECK(end - last_event > time::seconds(10));
  h.client.on_timeout(end - time::milliseconds(1));
  CHECK(h.client.state() == conn_state::closing);
  h.client.on_timeout(end);
  CHECK(h.client.state() == conn_state::closed);
}

TEST_CASE("quic closing: a close's closing period starts at the driver's first turn after it, "
          "a send or a timer") {
  for (const bool by_send : {true, false}) {
    established<> peers;
    auto& h = peers.h;
    REQUIRE(h.settle(time::milliseconds(100)));
    h.now += time::seconds(10);
    h.client.close(9);
    CHECK(h.client.next_timeout() <= h.now); // due: the period is not started
    if (by_send)
      REQUIRE(h.flush()); // a driver that sends first
    else
      h.client.on_timeout(h.now); // one whose timer fires first
    REQUIRE(h.client.state() == conn_state::closing);
    const instant end = h.client.next_timeout();
    CHECK(end > h.now);
    CHECK(end - h.now < time::seconds(10));
  }
}
