// Exceptions across co_await in a no-OS image (decision 0096 items 5, 6 and 16), on the
// in-tree unwinder and C++ runtime: `task`, `when_all`, `exec::task_scope` and a detached
// task, driven by an executor over a stepped clock. Every case prints a line the QEMU
// test expects and checks that no exception is left on the core.
//
// Cases:
// - chain: a throw at the bottom of eight awaits is caught at the top; every frame's
//   locals were destroyed; while it propagates, two records live (the exception and the
//   dependent one of the rethrow), however deep the chain; the exception's
//   trace record (throw-trace's capture, decision 0107 item 3) holds the chain of
//   coroutines it left, printed as frame lines tools/symbolize/symbolize.py names;
// - when_all: two children throw, the parent resumes after both and catches the first;
// - scope: a task_scope's child throws, a sibling sleeping on the scope's token ends
//   canceled at once, one without it runs on, and join rethrows the first exception
//   after the last child, with the other child's exception counted as dropped;
// - join: the same three tasks under `exec::when_all` with a cancel source: the first
//   throw requests it, and the join rethrows that exception after the last task;
// - held: twenty tasks hold an exception_ptr across a suspension while another exception
//   propagates through an await: twenty-two live, and nothing fails;
// - cancel: a sleep a deadline cancels returns `canceled` as a value up two frames;
// - parameter: an object passed by value lives as long after its call as `task`'s await
//   relies on (coro/task.hpp's parameter_outlives_call);
// - quiet: a program that exec::run(machine, launch) runs ends beside an exec::quiet_timer,
//   which it did not wait for.
//
// With VTR_CORO_EXCEPTIONS_FATAL defined the image runs those, then one case that must
// panic, printing its first line: 1, a spawned task's escaping exception (the panic names
// the task and the type).
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>

#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/cxxabi/abi.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/quiet_timer.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/throw_trace/trace.hpp>

#ifndef VTR_CORO_EXCEPTIONS_FATAL
#define VTR_CORO_EXCEPTIONS_FATAL 0
#endif

// A VM image (uefi-common's runtime) prints its image line before the frames.
#ifndef VTR_CORO_EXCEPTIONS_IMAGE_LINE
#define VTR_CORO_EXCEPTIONS_IMAGE_LINE 0
#endif
#if VTR_CORO_EXCEPTIONS_IMAGE_LINE
// uefi-common's runtime: "build ID at 0xSTART" (not terminated); the length written.
extern "C" std::size_t vtr_image_line(char* out, std::size_t size) noexcept;
#endif

namespace {

using vtr::task;
using vtr::time::duration;
using vtr::time::instant;
using vtr::time::milliseconds;

std::size_t live_now() noexcept { return vtr::cxxabi::this_core_state().live(); }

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

// A std::exception, so throw_trace::find gives a caught one's record.
struct boom : std::exception {
  explicit boom(int c) noexcept : code(c) {}
  int code;
};

int frames_unwound = 0;
std::size_t peak_in_flight = 0;

struct frame_guard {
  ~frame_guard() {
    ++frames_unwound;
    if (live_now() > peak_in_flight)
      peak_in_flight = live_now();
  }
};

task<int> chain(int depth) {
  const frame_guard guard;
  if (depth == 0)
    throw boom{depth + 42};
  const int below = co_await chain(depth - 1);
  co_return below + 1;
}

// Writes the function naming the awaiting coroutine's frame (what the trace's walk reads
// there) to `*out`, without suspending it.
struct own_frame {
  std::uintptr_t* out;
  bool await_ready() noexcept { return false; }
  bool await_suspend(std::coroutine_handle<> self) noexcept {
    *out = vtr::frame_function(self.address());
    return false;
  }
  void await_resume() noexcept {}
};

// What chain_top saw: the code it caught, its own frame's function and the exception's
// trace record.
struct chain_seen {
  int caught = 0;
  std::uintptr_t top = 0;
  bool recorded = false;
  vtr::throw_trace::record found{};
};

task<void> chain_top(chain_seen* seen) {
  co_await own_frame{&seen->top};
  try {
    (void)co_await chain(8);
  } catch (const boom& e) {
    seen->caught = e.code;
    if (const auto r = vtr::throw_trace::find(e)) {
      seen->found = *r;
      seen->recorded = true;
    }
  }
}

// Prints the record's awaited part, the chain the exception left: chain's nine frames,
// chain_top, then the detached starter. The first eight are one function; the ninth is
// chain too, but Clang elides it into chain_top's frame, which names it by another clone
// (decision 0107 item 2). Each frame line is marked `(awaited)` for
// tools/symbolize/symbolize.py, after the image line that places a relocated image's
// addresses. With VTR_ASYNC_FRAMES each waiting coroutine is given by its await's site
// instead (vtr::detail::walk_awaiters): chain's eight awaits of chain are one site, chain_top's
// is another, and the throwing frame and the starter keep their functions.
bool prints_chain(const chain_seen& seen) {
  const vtr::throw_trace::record& r = seen.found;
#if VTR_ASYNC_FRAMES
  bool ok = seen.recorded && r.awaited == 11 && !r.awaited_truncated && r.awaiters[0] != 0 &&
            r.awaiters[1] != 0 && r.awaiters[1] != r.awaiters[0] && r.awaiters[9] != 0 &&
            r.awaiters[9] != r.awaiters[1] && r.awaiters[9] != seen.top && r.awaiters[10] != 0 &&
            r.awaiters[10] != r.awaiters[9] && r.awaiters[10] != seen.top;
  for (std::size_t i = 2; i < 9; ++i)
    ok = ok && r.awaiters[i] == r.awaiters[1];
#else
  bool ok = seen.recorded && r.awaited == 11 && !r.awaited_truncated && r.awaiters[0] != 0 &&
            r.awaiters[8] != 0 && r.awaiters[8] != seen.top && r.awaiters[9] == seen.top &&
            r.awaiters[10] != seen.top && r.awaiters[10] != r.awaiters[0];
  for (std::size_t i = 1; i < 8; ++i)
    ok = ok && r.awaiters[i] == r.awaiters[0];
#endif
#if VTR_CORO_EXCEPTIONS_IMAGE_LINE
  char image[96];
  const std::size_t length = vtr_image_line(image, sizeof image - 1);
  image[length] = '\0';
  vtr::platform::print("image: %s\n", image);
#endif
  vtr::platform::print("coro chain trace %s: %u awaited frames, chain's nine, chain_top, its "
                       "starter\n",
                       ok ? "ok" : "FAILED", static_cast<unsigned>(r.awaited));
  for (std::uint8_t i = 0; i < r.awaited; ++i)
    vtr::platform::print("  #%u 0x%lx (awaited)\n", static_cast<unsigned>(i),
                         static_cast<unsigned long>(r.awaiters[i]));
  return ok;
}

bool chain_case() {
  chain_seen seen;
  vtr::start_detached(chain_top(&seen));
  bool ok = seen.caught == 42 && frames_unwound == 9 && peak_in_flight == 2 && live_now() == 0;
  vtr::platform::print("coro chain %s: caught %d, frames %d, peak records %d\n",
                       ok ? "ok" : "FAILED", seen.caught, frames_unwound,
                       static_cast<int>(peak_in_flight));
  ok = prints_chain(seen) && ok;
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
  const bool ok = caught == 1 && resumed.ns == milliseconds(5).ns && live_now() == 0;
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
                  live_now() == 0;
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
                  seen.joined.ns == milliseconds(9).ns && live_now() == 0;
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

// `holders` tasks each hold one exception while a throw propagates through one await (two
// records more, counted by chain's guards).
task<void> held_main(vtr::exec::executor& ex, int holders, std::size_t* held, std::size_t* peak) {
  vtr::exec::task_scope scope(ex);
  for (int i = 0; i < holders; ++i)
    scope.spawn(holds(ex, milliseconds(10)));
  (void)co_await ex.sleep_for(milliseconds(1)); // every holder now holds its own
  *held = live_now();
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
  vtr::exec::run(e.ex, held_main(e.ex, 20, &held, &peak), e.source);
  const bool ok = held == 20 && peak == 22 && live_now() == 0;
  vtr::platform::print("coro held %s: %d held across a suspension, peak %d records while one "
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
                  e.clock.at.ns == milliseconds(4).ns && live_now() == 0;
  vtr::platform::print("coro cancel %s: a value, no exception\n", ok ? "ok" : "FAILED");
  return ok;
}

task<void> spawns_failing(vtr::exec::executor& ex) {
  ex.spawn(fails_now(9), "image_worker");
  co_return;
}

// `alive` while the object lives.
struct sets_while_alive {
  bool* alive;
  explicit sets_while_alive(bool& at) noexcept : alive(&at) { at = true; }
  sets_while_alive(const sets_while_alive&) = delete;
  sets_while_alive& operator=(const sets_while_alive&) = delete;
  ~sets_while_alive() { *alive = false; }
};
int takes_it(sets_while_alive given) { return *given.alive ? 1 : 0; }

bool parameter_case() {
  int (*const volatile call)(sets_while_alive) = &takes_it;
  bool alive = false;
  const bool outlives = call(sets_while_alive(alive)) == 1 && alive;
  const bool ok = !alive && outlives == vtr::detail::parameter_outlives_call;
  vtr::platform::print("coro parameter %s: it lives to the end of the %s\n", ok ? "ok" : "FAILED",
                       outlives ? "full-expression" : "call");
  return ok;
}

// The stepped clock with its waiting, as exec::run takes a machine.
struct step_machine : step_source {
  [[nodiscard]] instant now() const noexcept { return clock->at; }
};

// Two quiet timers: one that is due while the program sleeps, and one long after it.
task<int> beside_quiet_timers(vtr::exec::executor& ex, int* fired) {
  constexpr auto counts = [](void* count) noexcept { ++*static_cast<int*>(count); };
  vtr::exec::quiet_timer soon(ex, fired, counts), late(ex, fired, counts);
  soon.arm(ex.now() + milliseconds(2));
  late.arm(ex.now() + milliseconds(5000));
  (void)co_await ex.sleep_for(milliseconds(4));
  co_return static_cast<int>(ex.armed_timers());
}

bool quiet_case() {
  step_clock clock;
  step_machine machine{{&clock}};
  int fired = 0;
  const int awaited = vtr::exec::run(
      machine, [&](vtr::exec::executor& ex) { return beside_quiet_timers(ex, &fired); });
  const bool ok = awaited == 0 && fired == 1 && clock.at.ns == milliseconds(4).ns;
  vtr::platform::print("coro quiet %s: the program ended at %d ms, with %d timer(s) fired\n",
                       ok ? "ok" : "FAILED", static_cast<int>(clock.at.ns / milliseconds(1).ns),
                       fired);
  return ok;
}

int fatal_case(int) {
  env e;
  vtr::platform::print("coro fatal: an exception escapes a spawned task\n");
  vtr::exec::run(e.ex, spawns_failing(e.ex), e.source);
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
  ok = parameter_case() && ok;
  ok = quiet_case() && ok;
  if (VTR_CORO_EXCEPTIONS_FATAL != 0)
    return fatal_case(VTR_CORO_EXCEPTIONS_FATAL);
  vtr::platform::print("coro exceptions %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}
