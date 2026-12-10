// Segment-level costs of tcp::connection, two connections joined in memory (no stack, no
// checksums): one full-sized segment through write, next_output, copy_payload, on_segment,
// read and the ACK back; and a 64 KiB transfer with delayed ACKs.
#include <cstring>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/tcp/tcp.hpp>

using namespace vtr;

namespace {
struct pair {
  std::vector<std::byte> mem = std::vector<std::byte>(4 * 65536);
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
    c[0].reset({mem.data(), 65536}, {mem.data() + 65536, 65536}, cfg);
    c[1].reset({mem.data() + 131072, 65536}, {mem.data() + 196608, 65536}, cfg);
    c[0].open_active(tcp::seq{1000}, now);
    for (int i = 0; i < 4; ++i)
      exchange();
  }
  // Moves every pending segment between the two sides once; returns the payload bytes moved.
  std::size_t exchange() {
    std::size_t moved = 0;
    for (int from = 0; from < 2; ++from) {
      while (auto o = c[from].next_output(now)) {
        c[from].copy_payload(*o, payload);
        o->seg.payload = std::span<const std::byte>(payload.data(), o->payload_length);
        moved += o->payload_length;
        if (from == 0 && !opened1) {
          c[1].open_passive(o->seg, tcp::seq{5000}, now);
          opened1 = true;
          continue;
        }
        c[1 - from].on_segment(o->seg, now);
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
