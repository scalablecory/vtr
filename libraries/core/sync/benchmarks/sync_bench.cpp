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
// Two producers into one consumer: the cells they write sit next to each other (and to
// the cells the consumer reads), so this is where cell padding shows.
namespace {
template <sync::cell_layout L>
void two_producers(std::uint64_t n) {
  static sync::mpsc_ring<std::uint64_t, 1024, sync::std_atomics, L> r;
  const std::uint64_t half = n / 2;
  auto produce = [half] {
    for (std::uint64_t i = 0; i < half;)
      if (r.try_push(i))
        ++i;
  };
  std::thread a(produce), b(produce);
  std::uint64_t got = 0;
  while (got < 2 * half)
    got += r.drain([](std::uint64_t&&) noexcept {});
  a.join();
  b.join();
}
} // namespace
BENCHMARK("sync: mpsc, two producer threads and one consumer, per message", n) {
  two_producers<sync::cell_layout::packed>(n);
}
BENCHMARK("sync: mpsc, two producers, cells padded to a line, per message", n) {
  two_producers<sync::cell_layout::padded>(n);
}

VTR_BENCH_MAIN
