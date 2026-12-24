#include <chrono>

#include <vtr/bench/bench.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/world.hpp>

namespace {
vtr::task<void> spin(vtr::exec::executor& ex, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i)
    co_await ex.yield();
}
} // namespace

BENCHMARK("executor: yield round trip through the ready queue", n) {
  vtr::sim::world w;
  vtr::sim::virtual_clock c(w);
  vtr::exec::executor ex{vtr::time::clock_ref(c)};
  vtr::exec::run(ex, spin(ex, n), w);
}

namespace {
struct steady {
  static vtr::time::instant now() noexcept {
    return vtr::time::instant{std::chrono::steady_clock::now().time_since_epoch().count()};
  }
};
// A pass of the loop that finds nothing due, over a real clock: with a timer armed for
// later, or with none.
void idle_passes(std::uint64_t n, bool with_timer) {
  steady clock;
  vtr::exec::executor ex{vtr::time::clock_ref(clock)};
  vtr::exec::timer later;
  later.on_fire = [](vtr::exec::timer*) noexcept {};
  if (with_timer)
    ex.arm(later, vtr::time::instant::max());
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(ex.fire_timers());
    vtr::bench::do_not_optimize(ex.run_ready(64));
  }
  ex.disarm(later);
}
} // namespace
BENCHMARK("executor: a pass with nothing to do, no timer armed", n) { idle_passes(n, false); }
BENCHMARK("executor: a pass with nothing to do, a timer armed", n) { idle_passes(n, true); }

namespace {
// Suspends until the benchmark posts the node, as a completion or an event does.
struct woken_from_outside {
  vtr::exec::schedule_node& node;
  static bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { node.handle = h; }
  static void await_resume() noexcept {}
};
vtr::task<void> woken(vtr::exec::schedule_node& node, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i)
    co_await woken_from_outside{node};
}
vtr::task<void> nothing() { co_return; }
} // namespace
BENCHMARK("executor: a pass that resumes one task, a timer armed", n) {
  steady clock;
  vtr::exec::executor ex{vtr::time::clock_ref(clock)};
  vtr::exec::timer later;
  later.on_fire = [](vtr::exec::timer*) noexcept {};
  ex.arm(later, vtr::time::instant::max());
  vtr::exec::schedule_node node;
  (void)ex.spawn(woken(node, n));
  for (std::uint64_t i = 0; i < n; ++i) {
    ex.post(node);
    vtr::bench::do_not_optimize(ex.fire_timers());
    vtr::bench::do_not_optimize(ex.run_ready(vtr::exec::loop_config{}.ready_budget));
  }
  ex.disarm(later);
}
BENCHMARK("executor: spawn a task that ends at once", n) {
  steady clock;
  vtr::exec::executor ex{vtr::time::clock_ref(clock)};
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(ex.spawn(nothing()));
}

VTR_BENCH_MAIN
