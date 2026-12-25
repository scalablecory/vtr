#include <chrono>

#include <vtr/bench/bench.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/within.hpp>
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

// The calls that hand out a token, each beside the older way to say the same. The tasks end
// at once, so what is counted is the starting, the joining and the deciding.
namespace {
vtr::task<bool> ends(vtr::io::cancel_token) { co_return true; }
vtr::task<void> ends_quietly(vtr::io::cancel_token) { co_return; }

using program = vtr::task<void> (*)(vtr::exec::executor&, std::uint64_t);
void run_program(program body, std::uint64_t n) {
  vtr::sim::world w;
  vtr::sim::virtual_clock c(w);
  vtr::exec::executor ex{vtr::time::clock_ref(c)};
  vtr::exec::run(ex, body(ex, n), w);
}

vtr::task<void> joins_over_source(vtr::exec::executor&, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::io::cancel_source over;
    co_await vtr::exec::when_all(over, ends(over.token()), ends(over.token()));
  }
}
vtr::task<void> joins_calls(vtr::exec::executor&, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto both = co_await vtr::exec::when_all(ends, ends);
    vtr::bench::do_not_optimize(both);
  }
}
vtr::task<void> races_over_source(vtr::exec::executor&, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::io::cancel_source over;
    const auto first =
        co_await vtr::exec::when_any(over, ends_quietly(over.token()), ends_quietly(over.token()));
    vtr::bench::do_not_optimize(first);
  }
}
vtr::task<void> races_calls(vtr::exec::executor&, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto first = co_await vtr::exec::when_any(ends, ends);
    vtr::bench::do_not_optimize(first);
  }
}
vtr::task<void> scopes_by_hand(vtr::exec::executor& ex, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::exec::task_scope scope(ex);
    for (int k = 0; k < 3; ++k)
      vtr::bench::do_not_optimize(scope.spawn(ends_quietly(scope.token())));
    co_await scope.join();
  }
}
void start_three(vtr::exec::open_scope& scope) {
  for (int k = 0; k < 3; ++k)
    scope.start(ends_quietly(scope.token()));
}
vtr::task<void> scopes(vtr::exec::executor&, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i)
    co_await vtr::exec::with_scope(start_three);
}
vtr::task<void> without_limit(vtr::exec::executor&, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    const bool done = co_await ends(vtr::io::cancel_token{});
    vtr::bench::do_not_optimize(done);
  }
}
vtr::task<void> limits(vtr::exec::executor& ex, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    const bool done = co_await vtr::io::within(ex, vtr::time::seconds(1), ends);
    vtr::bench::do_not_optimize(done);
  }
}
} // namespace
BENCHMARK("executor: when_all of two tasks, over a source", n) {
  run_program(joins_over_source, n);
}
BENCHMARK("executor: when_all of two calls", n) { run_program(joins_calls, n); }
BENCHMARK("executor: when_any of two tasks, over a source", n) {
  run_program(races_over_source, n);
}
BENCHMARK("executor: when_any of two calls", n) { run_program(races_calls, n); }
BENCHMARK("executor: a task_scope of three tasks", n) { run_program(scopes_by_hand, n); }
BENCHMARK("executor: with_scope of three tasks", n) { run_program(scopes, n); }
BENCHMARK("executor: a task without a limit", n) { run_program(without_limit, n); }
BENCHMARK("executor: a task within a limit", n) { run_program(limits, n); }

VTR_BENCH_MAIN
