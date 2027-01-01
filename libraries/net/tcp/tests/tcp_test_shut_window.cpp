// tcp_test: the other direction of a connection while one is shut. A probe's byte, or the
// FIN that goes as one, lies past the right edge of the peer's window. What number the
// sender's acknowledgments and its reset carry after it, and what a receiver with a shut
// window takes from a peer that numbers its own past the edge, as RFC 9293's SND.NXT says.
//
//   the probe is        an ACK or a reset we send         what we take, our window shut
//   on its way, lost    "... below its probe ..."         "... one past the edge ..."
//   refused             "... below its probe ..."         the same
//   accepted            "... behind a probe that ..."     an ordinary segment
//   the FIN             "... below a FIN ..."             an ordinary segment: a FIN is taken
//   none: a window that shrank under what was sent: "... a window that shrank ..."
#include "tcp_test.hpp"

using namespace vtr::tcp_testing;

namespace {
constexpr auto ACK = tcp::flag::ack, RST = tcp::flag::rst, SYN = tcp::flag::syn,
               FIN = tcp::flag::fin, URG = tcp::flag::urg;

tcp::config answers_at_once() {
  tcp::config cfg = test_config();
  cfg.quickack = true;
  return cfg;
}

// An acknowledgment from side `from`, `past` bytes behind what the other side expects, as
// that side's last segment says. It acknowledges what `from` last did.
tcp::segment next_from(const harness& h, int from, std::uint32_t past = 0) {
  tcp::segment s = h.last[from];
  s.sequence = h.last[1 - from].acknowledgment + past;
  s.flags = ACK;
  s.payload = {};
  s.mss = 0;
  s.wscale = -1;
  return s;
}
// Side 1 sends 10 bytes, `before` of them sent already, and keeps its window at `window`.
// Side 0's answer to them.
tcp::segment answer_to_data(harness& h, tcp::seq acknowledged, std::uint32_t before,
                            std::uint16_t window = 0) {
  static const auto bytes = pattern(10, 2);
  tcp::segment s = next_from(h, 1, before);
  s.acknowledgment = acknowledged;
  s.window = window;
  s.payload = bytes;
  h.c[0].on_segment(s, h.now);
  const auto answer = h.c[0].next_output(h.now);
  VTR_ASSERT(answer.has_value() && answer->payload_length == 0);
  CHECK_EQ(answer->seg.flags, ACK);
  CHECK(answer->seg.acknowledgment == s.sequence + 10);
  return answer->seg;
}
} // namespace

// --- what we send while the peer's window is shut ----------------------------------------

TEST_CASE("tcp: an acknowledgment stays below its probe of a shut window") {
  harness h(answers_at_once(), test_config(), 8192, 2000);
  close_window(h);
  const tcp::seq edge = next_probe(h).seg.sequence;
  // On its way, or lost: the peer expects the probe's byte.
  CHECK(answer_to_data(h, edge, 0).sequence == edge);
  // Refused, and refused again.
  for (std::uint32_t i = 1; i < 4; ++i) {
    peer_ack(h, edge, 0);
    CHECK(answer_to_data(h, edge, 10 * i).sequence == edge);
    CHECK(next_probe(h).seg.sequence == edge);
  }
}

TEST_CASE("tcp: an acknowledgment stays below its probe also where the peer's window has steps") {
  // The probe's one byte past the edge is less than a step, and yet no rounding.
  harness h(answers_at_once(), test_config(), 8192, 256 * 1024);
  h.connect();
  REQUIRE(h.c[0].send_shift() == 3u);
  REQUIRE(h.c[0].write(pattern(2000, 1)) == 2000u);
  const auto first = h.c[0].next_output(h.now);
  REQUIRE(first.has_value());
  while (h.c[0].next_output(h.now)) {
  }
  const tcp::seq edge = first->seg.sequence + 2000;
  REQUIRE(h.c[0].write(pattern(10, 1)) == 10u);
  peer_ack(h, edge, 0);
  CHECK(!h.c[0].next_output(h.now).has_value()); // the persist timer runs
  CHECK(next_probe(h).seg.sequence == edge);
  peer_ack(h, edge, 0);
  CHECK(answer_to_data(h, edge, 0).sequence == edge);
}

TEST_CASE("tcp: an acknowledgment goes behind a probe that the peer accepted") {
  harness h(answers_at_once(), test_config(), 8192, 2000);
  close_window(h);
  const tcp::seq edge = next_probe(h).seg.sequence;
  CHECK(answer_to_data(h, edge + 1, 0).sequence == edge + 1);
}

TEST_CASE("tcp: a reset stays below its probe of a shut window") {
  // One past the edge lies outside the peer's window, which drops it without a word (RFC
  // 5961 3.2), and never hears of the end.
  harness h(8192, 2000);
  close_window(h);
  const tcp::seq edge = next_probe(h).seg.sequence;
  peer_ack(h, edge, 0);
  h.c[0].abort();
  const auto reset = h.c[0].next_output(h.now);
  REQUIRE(reset.has_value());
  CHECK(reset->seg.has(RST));
  CHECK(reset->seg.sequence == edge);
  h.c[1].on_segment(reset->seg, h.now);
  REQUIRE(h.c[1].finished());
  CHECK(h.c[1].error() == io::error::connection_reset);
}

TEST_CASE("tcp: an acknowledgment stays below a FIN that the shut window refused") {
  harness h(answers_at_once(), test_config(), 8192, 2000);
  close_window(h);
  while (h.c[0].unsent_or_unacked() > 0) // the FIN alone is left
    peer_ack(h, next_probe(h).seg.sequence + 1, 0);
  h.c[0].shutdown_write();
  CHECK(!h.c[0].next_output(h.now).has_value());
  const auto fin = next_probe(h);
  REQUIRE(fin.seg.has(FIN));
  CHECK(answer_to_data(h, fin.seg.sequence, 0).sequence == fin.seg.sequence);
  CHECK(answer_to_data(h, fin.seg.sequence + 1, 10).sequence == fin.seg.sequence + 1);
}

TEST_CASE("tcp: an acknowledgment after a window that shrank stays at its edge") {
  // 3000 bytes sent, none acknowledged, and the peer takes back all of its window but 1000.
  harness h(answers_at_once(), test_config());
  h.connect();
  REQUIRE(h.c[0].write(pattern(3000, 1)) == 3000u);
  const auto first = h.c[0].next_output(h.now);
  REQUIRE(first.has_value());
  while (h.c[0].next_output(h.now)) {
  }
  const tcp::seq una = first->seg.sequence;
  CHECK(answer_to_data(h, una, 0, 1000).sequence == una + 1000);
}

TEST_CASE("tcp: a window taken back under data in flight costs an answer, and no wait") {
  // Both sides send. The segment that takes the window back crosses 3000 bytes, which then
  // arrive all the same: our acknowledgment at the window's new edge is an old one there. The
  // peer answers it, its answer acknowledges the 3000, and there it ends.
  harness h(answers_at_once(), answers_at_once());
  h.connect();
  const auto bytes = pattern(3000, 1), more = pattern(5000, 2);
  REQUIRE(h.c[0].write(bytes) == 3000u);
  REQUIRE(h.c[1].write(bytes) == 3000u);
  const auto first = h.c[1].next_output(h.now);
  REQUIRE(first.has_value());
  tcp::segment s = first->seg;
  s.payload = std::span(bytes).first(first->payload_length);
  s.window = 1000;
  h.flush(0); // the 3000 bytes leave
  h.c[0].on_segment(s, h.now);
  const auto sent = h.sent[0].size();
  REQUIRE(h.c[0].write(more) == more.size());
  REQUIRE(h.c[1].write(more) == more.size());
  const instant start = h.now;
  std::size_t got[2]{};
  std::byte buf[700];
  const bool done = h.run_until([&] {
    for (const int side : {0, 1})
      while (const std::size_t n = h.c[side].read(buf))
        got[side] += n;
    return (got[0] == 8000 && got[1] == 8000 &&
            h.c[0].unsent_or_unacked() + h.c[1].unsent_or_unacked() == 0) ||
           h.now > start + seconds(5);
  });
  CHECK(done);
  CHECK(h.now < start + milliseconds(30)); // three round trips; a timeout takes 200 ms
  REQUIRE(h.sent[0].size() > sent);
  const tcp::segment& answer = h.sent[0][sent].seg;
  CHECK(answer.sequence == s.acknowledgment + 1000); // at the edge, and old when it arrives
  CHECK_EQ(answer.flags, ACK);
  CHECK_EQ(h.c[0].stats().retransmissions + h.c[1].stats().retransmissions, 0u);
  // Nothing more is said once all of it has arrived.
  h.run_until([&] { return h.w.on_way.empty() || h.now > start + seconds(5); });
  const auto said = h.sent[0].size() + h.sent[1].size();
  CHECK(said <= 50u); // 16 segments of data, at most two ACKs for each, and the handshake
  h.run_until([&] { return h.now > start + seconds(5); }, 1000);
  CHECK_EQ(h.sent[0].size() + h.sent[1].size(), said);
}

TEST_CASE("tcp: an acknowledgment behind data in flight forgives what scaling rounds off") {
  // A receiver of 256 KiB counts its window in steps: what it offers may end up to a step
  // less one byte before the edge that it offered before, and it has taken none back.
  tcp::config big = answers_at_once();
  big.nodelay = true;
  for (const std::uint32_t short_by : {1u, 7u, 8u}) {
    harness h(big, test_config(), 8192, 256 * 1024);
    h.connect();
    REQUIRE(h.last[1].window != 0);
    REQUIRE(h.c[0].write(pattern(1008, 1)) == 1008u);
    const auto data = h.c[0].next_output(h.now);
    REQUIRE(data.has_value());
    while (h.c[0].next_output(h.now)) {
    }
    const unsigned shift = h.c[1].receive_shift();
    REQUIRE(shift == 3u);
    const tcp::seq end = data->seg.sequence + 1008;
    const auto offered = static_cast<std::uint16_t>((1008 - 8) >> shift);
    // The peer has `8 - short_by` of them, and its edge lies `short_by` before our end.
    const tcp::seq acknowledged = data->seg.sequence + (8 - short_by);
    const tcp::seq at = answer_to_data(h, acknowledged, 0, offered).sequence;
    CHECK(at == (short_by < 8 ? end : end - 8));
  }
}

TEST_CASE("tcp: a reset before the handshake's end follows our SYN, whatever window was offered") {
  harness h;
  h.c[0].open_active({1000}, h.now, 0);
  h.flush(0);
  tcp::segment syn = h.last[0];
  syn.window = 0;
  h.c[1].open_passive(syn, {5000}, h.now, 0);
  REQUIRE(h.c[1].next_output(h.now).has_value()); // the SYN-ACK
  h.c[1].abort();
  const auto reset = h.c[1].next_output(h.now);
  REQUIRE(reset.has_value());
  CHECK(reset->seg.has(RST));
  CHECK(reset->seg.sequence == tcp::seq{5001});
}

// --- what we take while our own window is shut -------------------------------------------

TEST_CASE("tcp: a shut window takes the acknowledgment of a peer one past the edge") {
  // The peer's probe was refused, and its acknowledgments follow the probe: lwIP does so.
  harness h(8192, 2000);
  close_window(h); // side 1's window is shut
  REQUIRE(h.c[1].write(pattern(500, 3)) == 500u);
  const auto data = h.c[1].next_output(h.now);
  REQUIRE(data.has_value());
  REQUIRE(data->payload_length == 500u);

  tcp::segment s = next_from(h, 0, 1);
  s.acknowledgment = data->seg.sequence + 500;
  s.window = 3000;
  h.c[1].on_segment(s, h.now);
  CHECK_EQ(h.c[1].unsent_or_unacked(), 0u);
  CHECK_EQ(h.c[1].send_window(), 3000u);
  CHECK(!h.c[1].next_output(h.now).has_value()); // and it is not told that it was wrong
  CHECK(!h.c[1].error().has_value());
}

TEST_CASE("tcp: a shut window takes nothing else one past the edge, and nothing two past it") {
  // What a stranger could send: none of it ends the connection or moves it.
  struct forged {
    const char* what;
    std::uint32_t past;
    std::uint8_t flags;
    std::size_t bytes;
    bool answered;
  };
  for (const forged& f :
       {forged{"two past the edge", 2, ACK, 0, true},
        forged{"one before it", UINT32_MAX, ACK, 0, true},
        forged{"a reset", 1, RST | ACK, 0, false}, forged{"a SYN", 1, SYN | ACK, 0, true}, //
        forged{"a FIN", 1, FIN | ACK, 0, true}, forged{"data", 1, ACK, 10, true},
        forged{"no ACK", 1, 0, 0, true}}) {
    const auto failed_before = vtr::testing::failures();
    harness h(8192, 2000);
    close_window(h);
    REQUIRE(h.c[1].write(pattern(500, 3)) == 500u);
    REQUIRE(h.c[1].next_output(h.now).has_value());
    static const auto bytes = pattern(10, 2);
    tcp::segment s = next_from(h, 0, f.past);
    s.acknowledgment = s.acknowledgment + 500;
    s.flags = f.flags;
    s.payload = std::span(bytes).first(f.bytes);
    h.c[1].on_segment(s, h.now);
    CHECK_EQ(h.c[1].unsent_or_unacked(), 500u);
    CHECK(h.c[1].current() == tcp::state::established);
    CHECK(h.c[1].next_output(h.now).has_value() == f.answered);
    if (vtr::testing::failures() != failed_before)
      std::printf("  with %s\n", f.what);
  }
}

TEST_CASE("tcp: an acknowledgment one past the edge is held to RFC 5961 like any other") {
  harness h(8192, 2000);
  close_window(h);
  tcp::segment s = next_from(h, 0, 1);
  s.acknowledgment = s.acknowledgment + 1; // of a byte that was never sent
  h.c[1].on_segment(s, h.now);
  CHECK_EQ(h.c[1].stats().challenge_acks, 1u);
}

TEST_CASE("tcp: urgent data is announced one past the edge of a shut window too") {
  harness h(8192, 2000);
  close_window(h);
  const auto marks = h.c[1].stats().urgent_marks;
  tcp::segment s = next_from(h, 0, 1);
  s.flags = ACK | URG;
  s.urgent = 5;
  h.c[1].on_segment(s, h.now);
  CHECK_EQ(h.c[1].stats().urgent_marks, marks + 1);
}

TEST_CASE("tcp: a window told one past the edge doesn't outlive the next one told at it") {
  // Both windows are shut. The peer's ACK follows its refused probe; its window opens with
  // the probe's own byte, which has the older number and the newer window.
  harness h(8192, 2000);
  close_window(h);
  tcp::segment s = next_from(h, 0, 1);
  s.window = 0;
  h.c[1].on_segment(s, h.now);
  CHECK_EQ(h.c[1].send_window(), 0u);
  static const auto byte = pattern(1, 2);
  s.sequence = s.sequence - 1;
  s.payload = byte;
  s.window = 4000;
  h.c[1].on_segment(s, h.now);
  CHECK_EQ(h.c[1].send_window(), 4000u);
}

// --- both --------------------------------------------------------------------------------

TEST_CASE("tcp: a direction goes on at its own pace while the other's window is shut") {
  // Side 1 reads nothing for ten minutes and writes 300 bytes each second. Side 0, which
  // has more for it, reads at once. Each piece is acknowledged within a round trip and the
  // delay of an acknowledgment: nothing waits for a probe or is sent twice.
  harness h(8192, 2000);
  close_window(h);
  const auto piece = pattern(300, 4);
  std::byte buf[700];
  const auto sent_twice = h.c[1].stats().retransmissions;
  for (int second = 0; second < 600; ++second) {
    REQUIRE(h.c[1].write(piece) == piece.size());
    const instant start = h.now;
    std::size_t got = 0;
    const bool taken = h.run_until([&] {
      while (const std::size_t n = h.c[0].read(buf))
        got += n;
      return h.c[1].unsent_or_unacked() == 0 || h.now > start + milliseconds(60);
    });
    REQUIRE(taken);
    REQUIRE(h.c[1].unsent_or_unacked() == 0u);
    CHECK_EQ(got, piece.size());
    h.run_until([&] { return h.now >= start + seconds(1); });
  }
  CHECK_EQ(h.c[1].stats().retransmissions, sent_twice);
  CHECK(h.c[0].stats().window_probes > 10u);
}
