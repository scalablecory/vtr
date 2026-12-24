// The TCP state machine in isolation: two connections joined by a simulated wire with
// virtual time, loss and reordering (the full stack is tested in netstack). This header
// holds the scaffolding every file of the tcp_test target shares (and its five build
// variants); the cases are in the tcp_test_*.cpp files beside it.
//
// Sections, by file (each opens with a "// --- " banner):
//   tcp_test_basics.cpp       connection basics, path MTU and loss recovery; zero window and
//                             the persist timer; resets, silent peers and malformed
//                             segments; zero-copy receive and send
//   tcp_test_options.cpp      window scaling and timestamps; timestamps and PAWS
//   tcp_test_sack_rack.cpp    selective acknowledgment; RACK-TLP
//   tcp_test_reordering.cpp   late segments: RACK's reordering window and D-SACKs
//   tcp_test_congestion.cpp   explicit congestion notification; congestion control and
//                             recovery
//   tcp_test_acks_timers.cpp  Nagle, delayed and out-of-order ACKs; urgent data, keep-alive
//                             and the MSS floor; the retransmission timer; blind injection
//   tcp_test_pacing.cpp       pacing
//   tcp_test_rfc9293.cpp      RFC 9293 MUSTs; RFC 9293 Appendix B rows
//   tcp_test_peers.cpp        peer behaviour, exchange by exchange; the deviations of
//                             decision 0022; the phase 7 review
//   tcp_test_ending.cpp       keep-alive in the half-closed states; no timer and at most one
//                             reset left once a connection ends
// `tools/check.py list "tcp: <words>"` finds a case by name.
#pragma once

#include <vtr/core/panic.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <random>
#include <vector>

using namespace vtr;
using namespace vtr::time;

namespace vtr::tcp_testing {
const io::ipv4_address A = io::ipv4_address::from_octets(10, 0, 0, 1),
                       B = io::ipv4_address::from_octets(10, 0, 0, 2);

struct packet {
  instant at;
  int to; // 0 or 1
  std::vector<std::byte> bytes;
  std::uint8_t ecn = 0; // the IP header's ECN field
};

struct wire {
  std::mt19937_64 rng{7};
  double loss = 0, reorder = 0;
  duration latency = milliseconds(5);
  std::uint32_t drop_nth = 0;          // drop the nth data segment (1-based), from side 0
  std::vector<std::uint32_t> drop_set; // and these (1-based), from side 0
  std::vector<std::uint32_t> ce_set;   // data segments from side 0 a router marks CE, if ECT
  std::uint32_t sent_data = 0;
  std::size_t max_payload = SIZE_MAX; // larger segments vanish (a path MTU black hole)
  std::size_t largest_delivered = 0;  // payload bytes, since the test last reset it
  std::deque<packet> q;
  std::uint64_t delivered = 0, dropped = 0;
};

// MSS 1000. Timestamps off: the cases that count segments and bytes take whole MSS-sized
// segments; the timestamps cases, and the transfers under loss and reordering, turn them
// on (ts_config).
inline tcp::config test_config() {
  tcp::config cfg{};
  cfg.mss = 1000;
#if VTR_TCP_TIMESTAMPS
  cfg.timestamps = false;
#endif
#if VTR_TCP_RACK
  cfg.rack = false; // the RFC 6298/6582/6675 timelines without probes; rack_config has it
#endif
#if VTR_TCP_PACING
  cfg.pacing = false; // the timelines unpaced; the pacing cases turn it on
#endif
  return cfg;
}
[[maybe_unused]] inline tcp::config rack_config() {
  tcp::config cfg = test_config();
#if VTR_TCP_RACK
  cfg.rack = true;
#endif
  return cfg;
}
[[maybe_unused]] inline tcp::config ts_config() {
  tcp::config cfg{};
  cfg.mss = 1000;
#if VTR_TCP_PACING
  cfg.pacing = false;
#endif
  return cfg;
}

struct harness {
  std::vector<std::byte> mem;
  tcp::connection c[2];
  wire w;
  instant now{};
  tcp::config cfg = test_config();
  // Segments each side has sent: pure ACKs (no data, no SYN/FIN/RST) and data segments.
  std::uint64_t pure_acks[2]{}, data_segments[2]{};
  std::uint64_t data_fin_segments[2]{}; // data segments that also carried the FIN
  tcp::segment last[2]{};               // the last segment each side sent (payload not kept)
  std::vector<tcp::outgoing> sent[2];   // every segment each side sent (payload not kept)
  std::vector<instant> sent_at[2];      // and when

  explicit harness(std::size_t rx0 = 8192, std::size_t rx1 = 8192)
      : harness(test_config(), test_config(), rx0, rx1) {}
  harness(const tcp::config& cfg0, const tcp::config& cfg1, std::size_t rx0 = 8192,
          std::size_t rx1 = 8192, std::size_t tx = 8192, tcp::challenge_limiter* limiter = nullptr)
      : mem(rx0 + rx1 + 2 * tx) {
    c[0].reset({mem.data(), rx0}, {mem.data() + rx0, tx}, cfg0, limiter);
    c[1].reset({mem.data() + rx0 + tx, rx1}, {mem.data() + rx0 + tx + rx1, tx}, cfg1, limiter);
  }
  // Segmentation offload: burst[i] is side i's next_output burst; its multi-segment
  // outputs are cut here as a device would (FIN and PSH on the last piece only).
  std::uint32_t burst[2]{};
  std::uint64_t bursts[2]{};             // outputs that carried several segments
  std::size_t largest_output[2]{};       // the largest payload one output carried
  std::uint32_t burst_segment_size[2]{}; // the segment size of the last of them
  std::uint64_t flagged_bursts[2]{};     // of them, outputs carrying CWR or URG
  std::uint64_t ragged_bursts[2]{};      // of them, outputs not cut on a segment boundary
  void flush(int from) {
    while (auto big = c[from].next_output(now, burst[from])) {
      largest_output[from] = std::max(largest_output[from], big->payload_length);
      if (big->segment_size == 0) {
        emit(from, *big);
        continue;
      }
      ++bursts[from];
      burst_segment_size[from] = big->segment_size;
      if (big->seg.flags & (tcp::flag::cwr | tcp::flag::urg))
        ++flagged_bursts[from];
      // Not whole segments, yet not the end of what was written (no PSH): a burst must
      // be cut as single segments would have been.
      if (big->payload_length % big->segment_size != 0 && !(big->seg.flags & tcp::flag::psh))
        ++ragged_bursts[from];
      for (std::size_t off = 0; off < big->payload_length; off += big->segment_size) {
        tcp::outgoing piece = *big;
        piece.segment_size = 0;
        piece.payload_offset = big->payload_offset + off;
        piece.payload_length = std::min<std::size_t>(big->segment_size, big->payload_length - off);
        piece.seg.sequence = big->seg.sequence + static_cast<std::uint32_t>(off);
        if (off + piece.payload_length < big->payload_length)
          piece.seg.flags &= static_cast<std::uint8_t>(~(tcp::flag::fin | tcp::flag::psh));
        emit(from, piece);
      }
    }
  }
  void emit(int from, std::optional<tcp::outgoing> o) {
    {
      if (o->payload_length > 0)
        ++data_segments[from];
      if (o->payload_length > 0 && (o->seg.flags & tcp::flag::fin))
        ++data_fin_segments[from];
      else if (o->seg.flags == tcp::flag::ack)
        ++pure_acks[from];
      std::vector<std::byte> buf(tcp::header_length(o->seg) + o->payload_length);
      o->seg.source_port = from == 0 ? 1000 : 80;
      o->seg.destination_port = from == 0 ? 80 : 1000;
      last[from] = o->seg;
      sent[from].push_back(*o);
      sent_at[from].push_back(now);
      c[from].copy_payload(*o, std::span(buf).subspan(tcp::header_length(o->seg)));
      tcp::write(buf, o->seg, from == 0 ? A : B, from == 0 ? B : A);
      std::uint8_t ecn = 0;
#if VTR_TCP_ECN
      ecn = o->seg.ecn;
#endif
      if (from == 0 && o->payload_length > 0) {
        ++w.sent_data;
        if (w.sent_data == w.drop_nth ||
            std::find(w.drop_set.begin(), w.drop_set.end(), w.sent_data) != w.drop_set.end()) {
          ++w.dropped;
          return;
        }
        if (ecn != 0 && std::find(w.ce_set.begin(), w.ce_set.end(), w.sent_data) != w.ce_set.end())
          ecn = 3; // CE
      }
      if (std::uniform_real_distribution<>(0, 1)(w.rng) < w.loss ||
          o->payload_length > w.max_payload) {
        ++w.dropped;
        return;
      }
      w.largest_delivered = std::max(w.largest_delivered, o->payload_length);
      duration lat = w.latency;
      if (std::uniform_real_distribution<>(0, 1)(w.rng) < w.reorder)
        lat = lat + milliseconds(3);
      w.q.push_back({now + lat, 1 - from, std::move(buf), ecn});
    }
  }
  // Advances to the next event (delivery or timer). False if nothing is left.
  bool step() {
    flush(0);
    flush(1);
    instant next = instant::max();
    std::size_t idx = 0;
    for (std::size_t i = 0; i < w.q.size(); ++i)
      if (w.q[i].at < next) {
        next = w.q[i].at;
        idx = i;
      }
    instant timer = std::min(c[0].next_deadline(), c[1].next_deadline());
    if (next == instant::max() && timer == instant::max())
      return false;
    if (timer < next) {
      now = timer;
      c[0].on_timer(now);
      c[1].on_timer(now);
      return true;
    }
    now = next;
    packet p = std::move(w.q[idx]);
    w.q.erase(w.q.begin() + static_cast<std::ptrdiff_t>(idx));
    auto s = tcp::parse(p.bytes, p.to == 1 ? A : B, p.to == 1 ? B : A, true);
    VTR_ASSERT(s.has_value());
#if VTR_TCP_ECN
    s->ecn = p.ecn;
#endif
    ++w.delivered;
    c[p.to].on_segment(*s, now);
    return true;
  }
  template <class F>
  bool run_until(F&& cond, int max_steps = 200000) {
    for (int i = 0; i < max_steps; ++i) {
      if (cond())
        return true;
      if (!step())
        return cond();
    }
    return false;
  }
  void connect(std::uint32_t iss0 = 1000, std::uint32_t iss1 = 5000) {
    c[0].open_active({iss0}, now, 0);
    flush(0);
    // Deliver the SYN to a "listener": open_passive on side 1.
    packet p = std::move(w.q.front());
    w.q.pop_front();
    now = p.at;
    auto syn = tcp::parse(p.bytes, A, B, true);
    VTR_ASSERT(syn && syn->has(tcp::flag::syn));
    c[1].open_passive(*syn, {iss1}, now, 0);
    VTR_ASSERT(run_until([&] {
      return c[0].current() == tcp::state::established && c[1].current() == tcp::state::established;
    }));
  }
};

inline std::vector<std::byte> pattern(std::size_t n, unsigned seed) {
  std::vector<std::byte> v(n);
  for (std::size_t i = 0; i < n; ++i)
    v[i] = std::byte(static_cast<std::uint8_t>((i * 131 + seed) >> 3));
  return v;
}

// Sends `data` from side `from` and reads it on the other side.
inline bool transfer(harness& h, int from, const std::vector<std::byte>& data,
                     std::vector<std::byte>& got) {
  std::size_t sent = 0;
  std::byte buf[700];
  return h.run_until([&] {
    if (sent < data.size())
      sent += h.c[from].write(std::span(data).subspan(sent));
    std::size_t n;
    while ((n = h.c[1 - from].read(buf)) > 0)
      got.insert(got.end(), buf, buf + n);
    return got.size() >= data.size() || h.c[from].error() || h.c[1 - from].error();
  });
}

// The zero window helpers (tcp_test_basics.cpp), which later sections use too.
// Side 1 (a 2000-byte receive buffer, never read) closes its window with nothing in
// flight; side 0 then answers only to the scripted ACKs below. Returns side 0's next
// window probe, taken at the expiry of its persist timer.
inline tcp::outgoing next_probe(harness& h) {
  const instant t = h.c[0].next_deadline();
  VTR_ASSERT(t != instant::max());
  h.now = t;
  h.c[0].on_timer(t);
  auto o = h.c[0].next_output(t);
  VTR_ASSERT(o.has_value());
  return *o;
}
inline void close_window(harness& h) {
  h.connect();
  static const auto d = pattern(6000, 6);
  VTR_ASSERT(h.c[0].write(d) == d.size());
  VTR_ASSERT(h.run_until([&] { return h.c[0].send_window() == 0 && h.w.q.empty(); }));
  VTR_ASSERT(!h.c[0].next_output(h.now).has_value());
}
// Side 1's ACK of `ack` with window field `window`.
inline void peer_ack(harness& h, tcp::seq ack, std::uint16_t window) {
  tcp::segment s = h.last[1];
  s.sequence = s.sequence + s.length(); // side 1's SND.NXT (its last may be the SYN-ACK)
  s.flags = tcp::flag::ack;
  s.payload = {};
  s.mss = 0;
  s.wscale = -1;
  s.acknowledgment = ack;
  s.window = window;
  h.c[0].on_segment(s, h.now);
}
// Side 0 sends more than 2 GiB, half the sequence space, a round trip for each 8000 bytes,
// and nothing is lost. Its last segment is the only one in `sent`. Returns its SND.UNA.
inline tcp::seq send_half_the_space(harness& h) {
  const std::vector<std::byte> data = pattern(8000, 5);
  tcp::seq una{};
  for (std::uint64_t sent = 0; sent < 0x80002000u; sent += data.size()) {
    VTR_ASSERT(h.c[0].write(data) == data.size());
    while (const auto o = h.c[0].next_output(h.now)) {
      una = o->seg.sequence + static_cast<std::uint32_t>(o->payload_length);
      h.sent[0].assign(1, *o);
    }
    h.now = h.now + milliseconds(10);
    peer_ack(h, una, h.last[1].window);
  }
  return una;
}

#if VTR_TCP_SACK
// The SACK helpers (tcp_test_sack_rack.cpp, tcp_test_reordering.cpp).
// An ACK from side 1 (ISS 5000, nothing sent) acknowledging `ack` with SACK `blocks`.
inline tcp::segment
sack_ack(const harness& h, std::uint32_t ack,
         std::initializer_list<std::pair<std::uint32_t, std::uint32_t>> blocks) {
  tcp::segment s;
  s.source_port = 80;
  s.destination_port = 1000;
  s.sequence = {5001};
  s.acknowledgment = {ack};
  s.flags = tcp::flag::ack;
  s.window = h.last[1].window;
  for (const auto& [b, e] : blocks)
    s.sack[s.sack_count++] = {{b}, {e}};
  return s;
}
// Side 0 has `n` more bytes in flight, all of them lost.
inline void in_flight(harness& h, std::size_t n) {
  h.c[0].write(pattern(n, 9));
  h.flush(0);
  h.w.q.clear();
}
#endif
} // namespace vtr::tcp_testing

using namespace vtr::tcp_testing;
