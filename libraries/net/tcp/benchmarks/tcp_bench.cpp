// Segment-level costs of tcp::connection, two connections joined in memory (no stack, no
// checksums): one full-sized segment through write, next_output, copy_payload, on_segment,
// read and the ACK back; a 64 KiB transfer with delayed ACKs, also in bursts for
// segmentation offload; a flight with one loss repaired through SACK (and RACK).
#include <cstring>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/tcp/tcp.hpp>

using namespace vtr;

namespace {
struct pair {
  std::vector<std::byte> mem = std::vector<std::byte>(2 * 65536); // the send rings
  paged_buffer_pool<> received{16384};
  tcp::connection c[2];
  time::instant now{1'000'000'000};
  std::vector<std::byte> payload = std::vector<std::byte>(65536);
  std::vector<std::byte> sink = std::vector<std::byte>(65536);
  bool opened1 = false;

  // `features`: 2, timestamps, SACK and RACK as configured by default; 1, RACK off; 0, all
  // three off (the cost of carrying them unused).
  explicit pair(bool quickack, int features = 2) {
    tcp::config cfg;
    cfg.quickack = quickack;
    cfg.nodelay = true;
#if VTR_TCP_RACK
    cfg.rack = features >= 2;
#endif
    if (features == 0) {
#if VTR_TCP_TIMESTAMPS
      cfg.timestamps = false;
#endif
#if VTR_TCP_SACK
      cfg.sack = false;
#endif
    }
    c[0].reset(received, {mem.data(), 65536}, cfg);
    c[1].reset(received, {mem.data() + 65536, 65536}, cfg);
    c[0].open_active(tcp::seq{1000}, now, 0);
    for (int i = 0; i < 4; ++i)
      exchange();
  }
  // Side 0's next_output burst (segmentation offload: its outputs are cut here as a device
  // would), and its data segments to lose: the `drop`th from now (1-based; 0 none).
  std::uint32_t burst = 0;
  unsigned drop = 0;
  // Moves every pending segment between the two sides once; returns the payload bytes moved.
  std::size_t exchange() {
    std::size_t moved = 0;
    for (int from = 0; from < 2; ++from) {
      while (auto o = c[from].next_output(now, from == 0 ? burst : 0)) {
        if (from == 0 && !opened1) {
          c[1].open_passive(o->seg, tcp::seq{5000}, now, 0);
          opened1 = true;
          continue;
        }
        const std::size_t step = o->segment_size ? o->segment_size : o->payload_length;
        for (std::size_t off = 0; off < o->payload_length || off == 0; off += step) {
          tcp::outgoing piece = *o;
          piece.payload_offset = o->payload_offset + off;
          piece.payload_length = std::min(step, o->payload_length - off);
          piece.seg.sequence = o->seg.sequence + static_cast<std::uint32_t>(off);
          if (off + piece.payload_length < o->payload_length)
            piece.seg.flags &= static_cast<std::uint8_t>(~(tcp::flag::fin | tcp::flag::psh));
          c[from].copy_payload(piece, payload);
          piece.seg.payload = std::span<const std::byte>(payload.data(), piece.payload_length);
          moved += piece.payload_length;
          if (from == 0 && piece.payload_length > 0 && drop > 0 && --drop == 0)
            continue; // lost
          c[1 - from].on_segment(piece.seg, now);
          if (o->payload_length == 0)
            break;
        }
      }
    }
    return moved;
  }
};
} // namespace

BENCHMARK("tcp: one 1460-byte segment end to end, ACKed", n) {
  pair p(true);
  std::byte data[1460]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    p.c[0].write(data);
    p.exchange(); // data out, in
    bench::do_not_optimize(p.c[1].read(p.sink));
    p.exchange(); // the ACK back
  }
}

BENCHMARK("tcp: one 1460-byte segment end to end, ACKed, no RACK", n) {
  pair p(true, 1);
  std::byte data[1460]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    p.c[0].write(data);
    p.exchange();
    bench::do_not_optimize(p.c[1].read(p.sink));
    p.exchange();
  }
}

BENCHMARK("tcp: one 1460-byte segment end to end, ACKed, no timestamps, SACK or RACK", n) {
  pair p(true, 0);
  std::byte data[1460]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    p.c[0].write(data);
    p.exchange();
    bench::do_not_optimize(p.c[1].read(p.sink));
    p.exchange();
  }
}

BENCHMARK("tcp: 64 KiB transfer, delayed ACKs (per 64 KiB)", n) {
  pair p(false);
  for (std::uint64_t i = 0; i < n; ++i) {
    std::size_t sent = 0, got = 0;
    while (got < 65536) {
      sent += p.c[0].write(std::span(p.payload).subspan(0, 65536 - sent));
      p.exchange();
      got += p.c[1].read(p.sink);
      p.now.ns += 1000;
      p.c[0].on_timer(p.now);
      p.c[1].on_timer(p.now);
    }
    p.now.ns += 300'000'000; // let the delayed ACK go
    p.c[1].on_timer(p.now);
    p.exchange();
  }
}

BENCHMARK("tcp: 64 KiB transfer in 16 KiB bursts (segmentation offload; per 64 KiB)", n) {
  pair p(false);
  p.burst = 16384;
  for (std::uint64_t i = 0; i < n; ++i) {
    std::size_t sent = 0, got = 0;
    while (got < 65536) {
      sent += p.c[0].write(std::span(p.payload).subspan(0, 65536 - sent));
      p.exchange();
      got += p.c[1].read(p.sink);
      p.now.ns += 1000;
      p.c[0].on_timer(p.now);
      p.c[1].on_timer(p.now);
    }
    p.now.ns += 300'000'000;
    p.c[1].on_timer(p.now);
    p.exchange();
  }
}

namespace {
// Ten segments, the third lost and repaired: SACK blocks on the duplicate ACKs, the
// scoreboard, (with `features` 2) RACK's log and timer, the retransmission (per flight).
void one_loss(std::uint64_t n, int features) {
  pair p(true, features);
  std::byte data[14600]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    p.drop = 3;
    p.c[0].write(data);
    std::size_t got = 0;
    for (int k = 0; got < sizeof data; ++k) {
      if (k > 100000)
        __builtin_trap(); // never repaired
      p.exchange();
      got += p.c[1].read(p.sink);
      p.now.ns += 1'000'000;
      p.c[0].on_timer(p.now);
      p.c[1].on_timer(p.now);
    }
    p.exchange();
  }
  bench::do_not_optimize(p.c[0].stats().retransmissions);
}
} // namespace

BENCHMARK("tcp: a 10-segment flight, one lost, repaired with SACK and RACK (per flight)", n) {
  one_loss(n, 2);
}
BENCHMARK("tcp: a 10-segment flight, one lost, repaired with SACK alone (per flight)", n) {
  one_loss(n, 1);
}

namespace {
// One congestion-avoidance ACK of one segment, the window kept near 100 segments (cut
// back whenever it passes 200) so that every call takes the same path.
template <class C>
void ca_acks(std::uint64_t n) {
  C c;
  c.init(1460, 10);
  time::instant now{0};
  while (c.window() < 100 * 1460)
    c.on_ack(1460, 1460, 1u << 30, now, time::milliseconds(10));
  c.on_triple_dup_ack(100 * 1460, 1460);
  c.on_recovery_exit();
  for (std::uint64_t i = 0; i < n; ++i) {
    now.ns += 100'000;
    c.on_ack(1460, 1460, 1u << 30, now, time::milliseconds(10));
    if (c.window() > 200 * 1460) {
      c.on_triple_dup_ack(c.window(), 1460);
      c.on_recovery_exit();
    }
  }
  bench::do_not_optimize(c.window());
}
} // namespace

BENCHMARK("tcp: Reno, one congestion-avoidance ACK", n) { ca_acks<tcp::reno>(n); }
BENCHMARK("tcp: CUBIC, one congestion-avoidance ACK", n) { ca_acks<tcp::cubic>(n); }

VTR_BENCH_MAIN
