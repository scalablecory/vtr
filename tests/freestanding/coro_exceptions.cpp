// Exceptions across co_await in a no-OS image (decision 0096 items 5, 6 and 16), on the
// in-tree unwinder and C++ runtime: `task`, `when_all`, `exec::task_scope` and a detached
// task, driven by an executor over a stepped clock. Every case prints a line the QEMU
// test expects and checks that the core's exception pool ends empty.
//
// Cases:
// - chain: a throw at the bottom of eight awaits is caught at the top; every frame's
//   locals were destroyed; while it propagates, the pool holds two slots (the exception
//   and the dependent record of the rethrow), however deep the chain;
// - when_all: two children throw, the parent resumes after both and catches the first;
// - scope: a task_scope's child throws, a sibling sleeping on the scope's token ends
//   canceled at once, one without it runs on, and join rethrows the first exception
//   after the last child, with the other child's exception counted as dropped;
// - join: the same three tasks under `exec::when_all` with a cancel source: the first
//   throw requests it, and the join rethrows that exception after the last task;
// - held: two tasks hold an exception_ptr across a suspension while a third propagates
//   through an await: four slots, the pool's size, and nothing fails;
// - cancel: a sleep a deadline cancels returns `canceled` as a value up two frames.
//
// With VTR_CORO_EXCEPTIONS_FATAL defined the image runs those, then one case that must
// panic, printing its first line: 1, a spawned task's escaping exception (the panic names
// the task and the type); 2, a third task holding an exception_ptr while a fourth
// propagates (five slots: the pool's exhaustion).
#include <cstddef>
#include <exception>

#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/cxxabi/abi.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/platform/platform.hpp>

#ifndef VTR_CORO_EXCEPTIONS_FATAL
#define VTR_CORO_EXCEPTIONS_FATAL 0
#endif

namespace {

using vtr::task;
using vtr::time::duration;
using vtr::time::instant;
using vtr::time::milliseconds;

std::size_t pool_in_use() noexcept { return vtr::cxxabi::this_core_state().pool.in_use(); }

// A clock the loop steps to each deadline: the image runs in no real time.
struct step_clock {
  instant at{};
  [[nodiscard]] instant now() const noexcept { return at; }
};
struct step_source {
  step_clock* clock;
  bool poll() noexcept { return false; }
  void wait(instant deadline) noexcept {
    if (deadline.ns == instant{}.ns + duration::max().ns)
      vtr::panic("coro exceptions: the loop waits with no timer armed");
    clock->at = deadline;
  }
};

struct env {
  step_clock clock;
  step_source source{&clock};
  vtr::exec::executor ex{vtr::time::clock_ref(clock)};
};

struct boom {
  int code;
};

int frames_unwound = 0;
std::size_t peak_in_flight = 0;

struct frame_guard {
  ~frame_guard() {
    ++frames_unwound;
    if (pool_in_use() > peak_in_flight)
      peak_in_flight = pool_in_use();
  }
};

task<int> chain(int depth) {
  const frame_guard guard;
  if (depth == 0)
    throw boom{depth + 42};
  const int below = co_await chain(depth - 1);
  co_return below + 1;
}

task<void> chain_top(int* caught) {
  try {
    (void)co_await chain(8);
  } catch (const boom& e) {
    *caught = e.code;
  }
}

bool chain_case() {
  int caught = 0;
  vtr::start_detached(chain_top(&caught));
  const bool ok = caught == 42 && frames_unwound == 9 && peak_in_flight == 2 && pool_in_use() == 0;
  vtr::platform::print("coro chain %s: caught %d, frames %d, peak slots %d\n", ok ? "ok" : "FAILED",
                       caught, frames_unwound, static_cast<int>(peak_in_flight));
  return ok;
}

task<void> throws_after(vtr::exec::executor& ex, duration d, int code) {
  (void)co_await ex.sleep_for(d);
  throw boom{code};
}

task<void> joins_two(vtr::exec::executor& ex, int* caught, instant* resumed) {
  try {
    co_await vtr::when_all(throws_after(ex, milliseconds(2), 1),
                           throws_after(ex, milliseconds(5), 2));
  } catch (const boom& e) {
    *caught = e.code;
  }
  *resumed = ex.now();
}

bool when_all_case() {
  env e;
  int caught = 0;
  instant resumed{};
  vtr::exec::run(e.ex, joins_two(e.ex, &caught, &resumed), e.source);
  const bool ok = caught == 1 && resumed.ns == milliseconds(5).ns && pool_in_use() == 0;
  vtr::platform::print("coro when_all %s: caught %d at %d ms\n", ok ? "ok" : "FAILED", caught,
                       static_cast<int>(resumed.ns / milliseconds(1).ns));
  return ok;
}

struct sleep_log {
  bool canceled = false;
  instant ended{};
};

task<void> sleeps_on(vtr::exec::executor& ex, duration d, vtr::io::cancel_token token, bool fail,
                     sleep_log* log) {
  const vtr::io::result<void> r = co_await ex.sleep_for(d, token);
  log->canceled = !r && r.error() == vtr::io::error::canceled;
  log->ended = ex.now();
  if (fail)
    throw boom{2};
}

struct scope_seen {
  int caught = 0;
  instant joined{};
  std::size_t dropped = 0;
};

task<void> scope_main(vtr::exec::executor& ex, sleep_log* logs, scope_seen* seen) {
  vtr::exec::task_scope scope(ex);
  scope.spawn(throws_after(ex, milliseconds(3), 1));
  scope.spawn(sleeps_on(ex, milliseconds(1000), scope.token(), true, &logs[0]));
  scope.spawn(sleeps_on(ex, milliseconds(9), {}, false, &logs[1]));
  try {
    co_await scope.join();
  } catch (const boom& e) {
    seen->caught = e.code;
  }
  seen->joined = ex.now();
  seen->dropped = scope.failures_dropped();
}

bool scope_case() {
  env e;
  sleep_log logs[2];
  scope_seen seen;
  vtr::exec::run(e.ex, scope_main(e.ex, logs, &seen), e.source);
  const bool ok = seen.caught == 1 && logs[0].canceled && logs[0].ended.ns == milliseconds(3).ns &&
                  !logs[1].canceled && seen.joined.ns == milliseconds(9).ns && seen.dropped == 1 &&
                  pool_in_use() == 0;
  vtr::platform::print("coro scope %s: caught %d, sibling canceled %d at %d ms, joined at %d ms, "
                       "dropped %d\n",
                       ok ? "ok" : "FAILED", seen.caught, logs[0].canceled ? 1 : 0,
                       static_cast<int>(logs[0].ended.ns / milliseconds(1).ns),
                       static_cast<int>(seen.joined.ns / milliseconds(1).ns),
                       static_cast<int>(seen.dropped));
  return ok;
}

struct join_seen {
  int caught = 0;
  instant joined{};
  bool requested = false;
};

task<void> join_main(vtr::exec::executor& ex, sleep_log* logs, join_seen* seen) {
  vtr::io::cancel_source src;
  try {
    co_await vtr::exec::when_all(src, throws_after(ex, milliseconds(3), 1),
                                 sleeps_on(ex, milliseconds(1000), src.token(), true, &logs[0]),
                                 sleeps_on(ex, milliseconds(9), {}, false, &logs[1]));
  } catch (const boom& e) {
    seen->caught = e.code;
  }
  seen->joined = ex.now();
  seen->requested = src.requested();
}

bool join_case() {
  env e;
  sleep_log logs[2];
  join_seen seen;
  vtr::exec::run(e.ex, join_main(e.ex, logs, &seen), e.source);
  const bool ok = seen.caught == 1 && seen.requested && logs[0].canceled &&
                  logs[0].ended.ns == milliseconds(3).ns && !logs[1].canceled &&
                  seen.joined.ns == milliseconds(9).ns && pool_in_use() == 0;
  vtr::platform::print("coro join %s: caught %d, sibling canceled %d at %d ms, joined at %d ms\n",
                       ok ? "ok" : "FAILED", seen.caught, logs[0].canceled ? 1 : 0,
                       static_cast<int>(logs[0].ended.ns / milliseconds(1).ns),
                       static_cast<int>(seen.joined.ns / milliseconds(1).ns));
  return ok;
}

task<void> fails_now(int code) {
  throw boom{code};
  co_return;
}

// Catches a task's exception and keeps it across a suspension, then lets it go.
task<void> holds(vtr::exec::executor& ex, duration d) {
  std::exception_ptr kept;
  try {
    co_await fails_now(7);
  } catch (...) {
    kept = std::current_exception();
  }
  (void)co_await ex.sleep_for(d);
}

// `holders` tasks each hold one slot while a throw propagates through one await (two
// slots more, counted by chain's guards).
task<void> held_main(vtr::exec::executor& ex, int holders, std::size_t* held, std::size_t* peak) {
  vtr::exec::task_scope scope(ex);
  for (int i = 0; i < holders; ++i)
    scope.spawn(holds(ex, milliseconds(10)));
  (void)co_await ex.sleep_for(milliseconds(1)); // every holder now holds its slot
  *held = pool_in_use();
  peak_in_flight = 0;
  int caught = 0;
  try {
    (void)co_await chain(1);
  } catch (const boom& e) {
    caught = e.code;
  }
  *peak = peak_in_flight;
  co_await scope.join();
  if (caught != 42)
    vtr::panic("coro exceptions: the propagating exception was not caught");
}

bool held_case() {
  env e;
  std::size_t held = 0;
  std::size_t peak = 0;
  vtr::exec::run(e.ex, held_main(e.ex, 2, &held, &peak), e.source);
  const bool ok = held == 2 && peak == vtr::cxxabi::slots_per_core && pool_in_use() == 0;
  vtr::platform::print("coro held %s: %d held across a suspension, peak %d slots while one "
                       "propagates\n",
                       ok ? "ok" : "FAILED", static_cast<int>(held), static_cast<int>(peak));
  return ok;
}

task<vtr::io::result<void>> cancel_leaf(vtr::exec::executor& ex, vtr::io::cancel_token token) {
  co_return co_await ex.sleep_for(milliseconds(1000), token);
}
task<void> cancel_top(vtr::exec::executor& ex, vtr::io::result<void>* out) {
  vtr::io::cancel_source src;
  const vtr::exec::executor::deadline d(ex, src, ex.now() + milliseconds(4));
  *out = co_await cancel_leaf(ex, src.token());
}

bool cancel_case() {
  env e;
  vtr::io::result<void> r;
  vtr::exec::run(e.ex, cancel_top(e.ex, &r), e.source);
  const bool ok = !r && r.error() == vtr::io::error::canceled &&
                  e.clock.at.ns == milliseconds(4).ns && pool_in_use() == 0;
  vtr::platform::print("coro cancel %s: a value, no exception\n", ok ? "ok" : "FAILED");
  return ok;
}

task<void> spawns_failing(vtr::exec::executor& ex) {
  ex.spawn(fails_now(9), "image_worker");
  co_return;
}

int fatal_case(int which) {
  env e;
  if (which == 1) {
    vtr::platform::print("coro fatal: an exception escapes a spawned task\n");
    vtr::exec::run(e.ex, spawns_failing(e.ex), e.source);
  } else {
    vtr::platform::print("coro fatal: three held and one propagating\n");
    std::size_t held = 0;
    std::size_t peak = 0;
    vtr::exec::run(e.ex, held_main(e.ex, 3, &held, &peak), e.source);
  }
  vtr::platform::print("coro fatal FAILED: no panic\n");
  return 1;
}

} // namespace

int vtr::platform::app_main() noexcept {
  bool ok = chain_case();
  ok = when_all_case() && ok;
  ok = scope_case() && ok;
  ok = join_case() && ok;
  ok = held_case() && ok;
  ok = cancel_case() && ok;
  if (VTR_CORO_EXCEPTIONS_FATAL != 0)
    return fatal_case(VTR_CORO_EXCEPTIONS_FATAL);
  vtr::platform::print("coro exceptions %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}
