#include <vtr/bench/bench.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sync/sync.hpp>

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

VTR_BENCH_MAIN
