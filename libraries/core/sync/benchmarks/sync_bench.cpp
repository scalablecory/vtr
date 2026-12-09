#include <vtr/bench/bench.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sync/rings.hpp>
#include <vtr/sync/sync.hpp>

#include <thread>

using namespace vtr;

namespace {
struct still_clock {
  time::instant now() const noexcept { return time::instant{0}; }
};
} // namespace

BENCHMARK("sync: channel try_send and try_receive", n) {
  still_clock c;
  exec::fixed_executor<4> ex{time::clock_ref(c)};
  sync::channel<int, 16> ch(ex);
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(ch.try_send(static_cast<int>(i)));
    auto v = ch.try_receive();
    bench::do_not_optimize(v);
  }
}

BENCHMARK("sync: semaphore try_acquire and release", n) {
  still_clock c;
  exec::fixed_executor<4> ex{time::clock_ref(c)};
  sync::semaphore s(ex, 1);
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(s.try_acquire());
    s.release();
  }
}

// Cross-core rings (decision 0029): the cost of a message on one thread (no contention),
// and across two threads (the cache-line transfer included).
BENCHMARK("sync: spsc push and drain, one thread, batches of 32", n) {
  static sync::spsc_ring<std::uint64_t, 1024> r;
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; i += 32) {
    for (std::uint64_t j = 0; j < 32; ++j)
      (void)r.try_push(i + j);
    r.drain([&](std::uint64_t&& v) noexcept { sum += v; });
  }
  bench::do_not_optimize(sum);
}
BENCHMARK("sync: mpsc push and drain, one thread, batches of 32", n) {
  static sync::mpsc_ring<std::uint64_t, 1024> r;
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; i += 32) {
    for (std::uint64_t j = 0; j < 32; ++j)
      (void)r.try_push(i + j);
    r.drain([&](std::uint64_t&& v) noexcept { sum += v; });
  }
  bench::do_not_optimize(sum);
}
BENCHMARK("sync: spsc between two threads, per message", n) {
  static sync::spsc_ring<std::uint64_t, 1024> r;
  std::thread producer([n] {
    for (std::uint64_t i = 0; i < n;)
      if (r.try_push(i))
        ++i;
  });
  std::uint64_t got = 0;
  while (got < n)
    got += r.drain([](std::uint64_t&&) noexcept {});
  producer.join();
}

VTR_BENCH_MAIN
