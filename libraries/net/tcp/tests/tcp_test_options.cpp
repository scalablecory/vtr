// tcp_test: window scaling and timestamps; timestamps and PAWS. The scaffolding and the
// list of files are in tcp_test.hpp.
#include "tcp_test.hpp"

// --- window scaling and timestamps (RFC 7323) --------------------------------------------

TEST_CASE("tcp: SYN windows are not scaled; later windows are, both ways (RFC 7323 2.2, 2.3)") {
  harness h(test_config(), test_config(), 262144, 262144, 262144);
  h.c[0].open_active({1000}, h.now);
  h.flush(0);
  REQUIRE(h.w.q.size() == 1u);
  auto syn = tcp::parse(h.w.q.front().bytes, A, B, true);
  REQUIRE(syn.has_value());
  CHECK_EQ(syn->window, 65535u); // 256 KiB of room, unscaled, so capped
  CHECK_EQ(syn->wscale, 3);
  h.w.q.clear();
  h.c[1].open_passive(*syn, {5000}, h.now);
  h.flush(1);
  REQUIRE(h.w.q.size() == 1u);
  auto synack = tcp::parse(h.w.q.front().bytes, B, A, true);
  REQUIRE(synack.has_value());
  CHECK_EQ(synack->window, 65535u);
  CHECK_EQ(synack->wscale, 3);
  REQUIRE(h.run_until([&] {
    return h.c[0].current() == tcp::state::established &&
           h.c[1].current() == tcp::state::established;
  }));
  const auto d = pattern(10, 21);
  h.c[0].write(d);
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
  // Side 1's ACK: free space 262134 shifted right by 3 (outgoing, 2.3)...
  CHECK_EQ(h.last[1].window, 262134u >> 3);
  // ...and side 0 shifts it back left (incoming, 2.3).
  CHECK_EQ(h.c[0].send_window(), (262134u >> 3) << 3);
}

TEST_CASE("tcp: the shift we offer stops at 14 however large the buffer (RFC 7323 2.3)") {
  // 2 GiB of receive buffer would want shift 15; the mapping is reserved, never touched.
  constexpr std::size_t big = std::size_t{1} << 31;
  void* m = mmap(nullptr, big + 8192, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  REQUIRE(m != MAP_FAILED);
  auto* p = static_cast<std::byte*>(m);
  {
    tcp::connection c;
    c.reset({p, big}, {p + big, 8192}, test_config());
    c.open_active({1000}, instant{});
    auto syn = c.next_output(instant{});
    CHECK(syn.has_value() && syn->seg.wscale == 14); // used once the SYN-ACK agrees
  }
  munmap(m, big + 8192);
}

TEST_CASE(
    "tcp: data up to the exact window edge is taken, past the rounded-down one (RFC 7323 2.4)") {
  harness h(test_config(), test_config(), 262144, 262144, 262144);
  h.connect(); // shift 3 both ways
  const auto ten = pattern(10, 22);
  h.c[0].write(ten);
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
  // 262134 bytes free; the ACK advertised 262134 >> 3 << 3 = 262128.
  REQUIRE(h.last[1].window == 262134u >> 3);
  std::byte one[1]{};
  h.c[0].write(std::span(one));
  auto out = h.c[0].next_output(h.now);
  REQUIRE(out.has_value());
  const tcp::segment tmpl = out->seg; // at side 1's RCV.NXT
  const auto d = pattern(262134, 23);
  auto deliver = [&](std::uint32_t from, std::uint32_t n) {
    tcp::segment s = tmpl;
    s.sequence = tmpl.sequence + from;
    s.payload = std::span(d).subspan(from, n);
    h.c[1].on_segment(s, h.now);
  };
  deliver(262128, 6); // past the advertised edge, inside the exact one
  deliver(262134, 1); // past the exact edge: not taken
  deliver(0, 262128); // the hole
  CHECK_EQ(h.c[1].readable_bytes(), 10u + 262134u);
}

TEST_CASE("tcp: a Timestamps option on a connection that did not negotiate it is ignored") {
  // RFC 7323 3.2: a connection without timestamps (the harness turns them off; a build
  // without them never has them) takes a peer's TSopt for nothing.
  harness h;
  h.connect();
  const auto d = pattern(20, 24);
  h.c[0].write(d);
  auto out = h.c[0].next_output(h.now);
  REQUIRE(out.has_value());
  std::vector<std::byte> plain(20 + out->payload_length);
  h.c[0].copy_payload(*out, std::span(plain).subspan(20));
  tcp::write(plain, out->seg, A, B);
  // The same segment with NOP, NOP, TSopt (kind 8, length 10) after the fixed header.
  const std::uint8_t ts[12] = {1, 1, 8, 10, 0, 0, 0, 1, 0, 0, 0, 0};
  std::vector<std::byte> with(plain.size() + 12);
  std::memcpy(with.data(), plain.data(), 20);
  std::memcpy(with.data() + 20, ts, 12);
  std::memcpy(with.data() + 32, plain.data() + 20, plain.size() - 20);
  with[12] = std::byte{8 << 4}; // data offset: 32 bytes
  auto seg = tcp::parse(with, A, B, false);
  REQUIRE(seg.has_value());
  CHECK_EQ(seg->payload.size(), 20u);
  h.c[1].on_segment(*seg, h.now);
  CHECK_EQ(h.c[1].readable_bytes(), 20u);
}

TEST_CASE("tcp: window scaling is used only when both sides offer it") {
  {
    harness h(test_config(), test_config(), 262144, 262144, 262144);
    h.connect();
    // 256 KiB >> 2 is 65536, one more than the field holds: shift 3.
    CHECK_EQ(h.c[0].receive_shift(), 3);
    CHECK_EQ(h.c[1].send_shift(), 3);
    CHECK_EQ(h.c[1].receive_shift(), 3);
    CHECK_EQ(h.c[0].send_shift(), 3);
    auto d = pattern(600000, 9);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    CHECK(h.c[1].send_window() > 65535u || h.c[0].send_window() > 65535u);
  }
  {
    auto off = test_config();
    off.window_scaling = false;
    harness h(test_config(), off, 262144, 262144, 8192);
    h.connect();
    CHECK_EQ(h.c[0].receive_shift(), 0);
    CHECK_EQ(h.c[0].send_shift(), 0);
    CHECK_EQ(h.c[1].receive_shift(), 0);
    CHECK(h.c[0].send_window() <= 65535u);
  }
}

// --- timestamps and PAWS (RFC 7323 3 to 5; decision 0042) --------------------------------

#if VTR_TCP_TIMESTAMPS
TEST_CASE("tcp: timestamps are on only when both SYNs carry them, and cost 12 bytes a segment") {
  {
    harness h(ts_config(), ts_config());
    h.connect();
    CHECK(h.c[0].timestamps_on());
    CHECK(h.c[1].timestamps_on());
    CHECK_EQ(h.c[0].peer_mss(), 988); // 1000 less the option (RFC 6691)
    auto d = pattern(20000, 3);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    CHECK(h.last[0].has_ts);
    CHECK(h.last[1].has_ts);
    CHECK_EQ(h.w.largest_delivered, 988u);
    CHECK_EQ(tcp::header_length(h.last[0]), 32u);
  }
  for (int side = 0; side < 2; ++side) { // either side without them: off for both
    harness h(side == 0 ? test_config() : ts_config(), side == 1 ? test_config() : ts_config());
    h.connect();
    CHECK(!h.c[0].timestamps_on());
    CHECK(!h.c[1].timestamps_on());
    CHECK_EQ(h.c[0].peer_mss(), 1000);
    auto d = pattern(5000, 4);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(!h.last[0].has_ts);
    CHECK(!h.last[1].has_ts);
  }
}

TEST_CASE("tcp: the timestamp clock counts milliseconds from the connection's offset") {
  harness h(ts_config(), ts_config());
  h.now = instant{} + milliseconds(5000);
  h.c[0].open_active({1000}, h.now, 0x12345678u);
  auto syn = h.c[0].next_output(h.now);
  REQUIRE(syn.has_value());
  CHECK(syn->seg.has_ts);
  CHECK_EQ(syn->seg.tsval, 0x12345678u + 5000u);
  CHECK_EQ(syn->seg.tsecr, 0u); // a SYN without ACK echoes nothing
}

namespace {
// A connected pair with timestamps whose side 0 sent 100 bytes, all read: `next` is a
// data segment side 1 would accept next, carrying side 0's latest timestamps.
struct ts_pair {
  harness h{ts_config(), ts_config()};
  tcp::segment next;
  std::byte data[10]{};
  ts_pair() {
    h.connect();
    const auto d = pattern(100, 5);
    std::vector<std::byte> g;
    VTR_ASSERT(transfer(h, 0, d, g));
    VTR_ASSERT(h.run_until([&] { return !h.step(); }) || true);
    next = h.last[0]; // the 100-byte segment (`last` keeps no payload)
    VTR_ASSERT(next.has_ts && h.c[1].readable_bytes() == 0 && h.data_segments[0] == 1);
    next.sequence = next.sequence + 100;
    next.flags = tcp::flag::ack | tcp::flag::psh;
    next.payload = std::span(data);
    next.source_port = 1000;
    next.destination_port = 80;
  }
  // Delivers `s` to side 1: whether its bytes were accepted, and whether side 1 then
  // has a segment to send (an ACK).
  std::pair<bool, bool> deliver(const tcp::segment& s) {
    const auto before = h.c[1].readable_bytes();
    h.c[1].on_segment(s, h.now);
    const bool took = h.c[1].readable_bytes() > before;
    const bool answers = h.c[1].next_output(h.now).has_value();
    return {took, answers};
  }
};
} // namespace

TEST_CASE("tcp: PAWS drops a segment older than TS.Recent and answers it with an ACK") {
  ts_pair p;
  auto old = p.next;
  old.tsval = p.next.tsval - 1; // in the window, but from before the last one accepted
  const auto [took, answers] = p.deliver(old);
  CHECK(!took);
  CHECK(answers);
  CHECK_EQ(p.h.c[1].stats().paws_rejected, 1u);
  CHECK(p.deliver(p.next).first); // the same bytes with a current timestamp: accepted
  // A RST is processed without the timestamps check (RFC 7323 5.3).
  auto rst = p.next;
  rst.flags = tcp::flag::rst;
  rst.payload = {};
  rst.sequence = p.next.sequence + 10;
  rst.tsval = p.next.tsval - 100;
  p.h.c[1].on_segment(rst, p.h.now);
  CHECK(p.h.c[1].current() == tcp::state::closed);
}

#if VTR_TCP_SACK
TEST_CASE("tcp: a duplicate PAWS drops is still reported as a D-SACK (RFC 2883 4, RFC 7323 5.3)") {
  ts_pair p;
  REQUIRE(p.deliver(p.next).first);
  auto dup = p.next; // the same 10 bytes again, with an older timestamp
  dup.tsval = p.next.tsval - 1;
  p.h.c[1].on_segment(dup, p.h.now);
  CHECK_EQ(p.h.c[1].stats().paws_rejected, 1u);
  auto ack = p.h.c[1].next_output(p.h.now);
  REQUIRE(ack.has_value());
  REQUIRE(ack->seg.sack_count >= 1);
  CHECK(ack->seg.sack[0].begin == p.next.sequence);
  CHECK(ack->seg.sack[0].end == p.next.sequence + 10);
}
#endif

TEST_CASE("tcp: PAWS forgets a TS.Recent more than 24 days old") {
  ts_pair p;
  auto old = p.next;
  old.tsval = p.next.tsval - 1000;
  p.h.now = p.h.now + seconds(25LL * 24 * 3600); // idle 25 days (no keep-alive)
  CHECK(p.deliver(old).first);
  CHECK_EQ(p.h.c[1].stats().paws_rejected, 0u);
}

TEST_CASE("tcp: once negotiated, a segment without timestamps is dropped silently") {
  ts_pair p;
  auto bare = p.next;
  bare.has_ts = false;
  const auto [took, answers] = p.deliver(bare);
  CHECK(!took);
  CHECK(!answers);
  CHECK_EQ(p.h.c[1].stats().ts_missing, 1u);
}

TEST_CASE("tcp: TS.Recent follows the segment the last ACK sent covers") {
  ts_pair p;
  // A later segment with a higher TSval is accepted and its TSval is echoed next.
  auto s = p.next;
  s.tsval = p.next.tsval + 7;
  p.h.c[1].on_segment(s, p.h.now);
  auto ack = p.h.c[1].next_output(p.h.now);
  if (!ack) { // a delayed ACK: let its timer run
    p.h.now = p.h.c[1].next_deadline();
    p.h.c[1].on_timer(p.h.now);
    ack = p.h.c[1].next_output(p.h.now);
  }
  REQUIRE(ack.has_value());
  CHECK_EQ(ack->seg.tsecr, p.next.tsval + 7);
  // A segment beyond Last.ACK.sent (out of order) does not move TS.Recent.
  auto ahead = p.next;
  ahead.sequence = p.next.sequence + 500;
  ahead.tsval = p.next.tsval + 50;
  p.h.c[1].on_segment(ahead, p.h.now);
  auto dup = p.h.c[1].next_output(p.h.now);
  REQUIRE(dup.has_value());
  CHECK_EQ(dup->seg.tsecr, p.next.tsval + 7);
}

TEST_CASE("tcp: with timestamps, the ACK of a retransmission gives an RTT sample") {
  // The handshake measures 10 ms; the path then slows to 200 ms each way and the first
  // data segment is lost. Karn's rule leaves the retransmission untimed; the echoed
  // timestamp still measures it, so SRTT moves toward 400 ms. Also with an ISS in the
  // upper half of the sequence space (the mark the sample is compared with starts there).
  auto srtt_after = [](bool ts, std::uint32_t iss = 1000) {
    harness h(ts ? ts_config() : test_config(), ts ? ts_config() : test_config());
    h.w.latency = milliseconds(5);
    h.connect(iss, iss + 4000);
    h.w.latency = milliseconds(200);
    h.w.drop_nth = 1;
    auto d = pattern(500, 6);
    std::vector<std::byte> g;
    VTR_ASSERT(transfer(h, 0, d, g));
    VTR_ASSERT(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
    VTR_ASSERT(h.c[0].stats().timeouts >= 1); // the 200 ms RTO is below the new RTT
    return h.c[0].stats().srtt;
  };
  const duration off = srtt_after(false), on = srtt_after(true);
  std::printf("SRTT after a lost first segment: %lld ms without timestamps, %lld with\n",
              static_cast<long long>(off.ns / 1'000'000),
              static_cast<long long>(on.ns / 1'000'000));
  CHECK(off < milliseconds(20));
  CHECK(on > milliseconds(40));
  CHECK(srtt_after(true, 0x90000000u) > milliseconds(40));
}

TEST_CASE("tcp: a window above 64 KiB off-link needs timestamps") {
  for (const bool ts : {false, true}) {
    auto far = ts_config();
    far.scaled_window_needs_timestamps = true;
    auto peer = ts ? ts_config() : test_config();
    harness h(peer, far, 262144, 262144, 262144);
    h.connect();
    CHECK_EQ(h.c[1].receive_shift(), 3); // the shift is negotiated either way
    auto d = pattern(300000, 8);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    if (ts)
      CHECK(h.c[0].send_window() > 65535u);
    else
      CHECK(h.c[0].send_window() <= 65535u);
  }
}
#endif
