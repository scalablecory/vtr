#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace vtr;
using namespace vtr::time;

static_assert(sizeof(exec::schedule_node) == 16);

namespace {
struct env {
  sim::world w{1};
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
};

task<void> sleeper(exec::executor& ex, duration d, std::vector<std::string>& log,
                   std::string name) {
  co_await ex.sleep_for(d);
  log.push_back(name);
}

task<void> yielder(exec::executor& ex, std::vector<std::string>& log, std::string name, int n) {
  for (int i = 0; i < n; ++i) {
    log.push_back(name + std::to_string(i));
    co_await ex.yield();
  }
}

task<void> main_timers(exec::executor& ex, std::vector<std::string>& log) {
  exec::task_scope scope(ex);
  scope.spawn(sleeper(ex, milliseconds(30), log, "c"));
  scope.spawn(sleeper(ex, milliseconds(10), log, "a"));
  scope.spawn(sleeper(ex, milliseconds(20), log, "b"));
  co_await scope.join();
  log.push_back("joined");
}
} // namespace

TEST_CASE("executor: timers fire in deadline order and scope joins") {
  env e;
  std::vector<std::string> log;
  exec::run(e.ex, main_timers(e.ex, log), e.w);
  REQUIRE(log.size() == 4);
  CHECK_EQ(log[0], "a");
  CHECK_EQ(log[1], "b");
  CHECK_EQ(log[2], "c");
  CHECK_EQ(log[3], "joined");
  CHECK(e.w.now() == instant{milliseconds(30).ns});
  CHECK_EQ(e.ex.stats().live_tasks, 0u);
}

namespace {
task<void> scope_quick() { co_return; }
task<void> scope_slow(exec::executor& ex) { co_await ex.yield(); }
task<void> scope_joiner(exec::task_scope& s, bool& joined, std::size_t& live_at_join) {
  co_await s.join();
  joined = true;
  live_at_join = s.live();
}
} // namespace

TEST_CASE("executor: a child spawned after the joiner was woken, finishing inline") {
  // The last child posted the joiner; before it ran, a child that finished inline posted
  // the same node again (the executor's double-post assertion).
  env e;
  exec::task_scope scope(e.ex);
  bool joined = false;
  std::size_t live_at_join = 99;
  scope.spawn(scope_slow(e.ex));
  e.ex.spawn(scope_joiner(scope, joined, live_at_join));
  e.ex.run_ready(1); // the child ends: the joiner is posted, not yet run
  scope.spawn(scope_quick());
  e.ex.run_ready(8);
  CHECK(joined);
  CHECK_EQ(live_at_join, 0u);
}

TEST_CASE("executor: join does not return while a child spawned after the wakeup lives") {
  // The joiner, posted by the last child, ran after a new child had started and suspended:
  // join() returned with live() == 1.
  env e;
  exec::task_scope scope(e.ex);
  bool joined = false;
  std::size_t live_at_join = 99;
  scope.spawn(scope_slow(e.ex));
  e.ex.spawn(scope_joiner(scope, joined, live_at_join));
  e.ex.run_ready(1);
  scope.spawn(scope_slow(e.ex)); // suspends in its yield
  e.ex.run_ready(1);
  CHECK(!joined || live_at_join == 0u);
  e.ex.run_ready(8);
  CHECK(joined);
  CHECK_EQ(live_at_join, 0u);
}

TEST_CASE("executor: a joiner destroyed while it waits is not resumed by the last child") {
  // join_awaiter had no destructor: the last child posted the destroyed frame.
  env e;
  exec::task_scope scope(e.ex);
  bool joined = false;
  std::size_t live_at_join = 99;
  scope.spawn(scope_slow(e.ex));
  {
    task<void> j = scope_joiner(scope, joined, live_at_join);
    j.handle().resume(); // suspends in join()
    REQUIRE(!j.handle().done());
  } // the frame is destroyed while it waits
  e.ex.run_ready(8); // the child ends: nothing may be posted
  CHECK(!joined);
  CHECK_EQ(scope.live(), 0u);
}

namespace {
// A spawned task waiting on a deadline it shares with a stop, as a connection does.
task<void> stoppable_wait(exec::executor& ex, io::cancel_token stop, bool* ended) {
  io::linked_cancel_source src(stop);
  exec::executor::deadline dl(ex, src.source(), ex.now() + seconds(30));
  co_await ex.sleep_for(seconds(60), src.token());
  *ended = true;
}
task<void> spawn_and_return(exec::executor& ex, io::cancel_token stop, bool* ended) {
  ex.spawn(stoppable_wait(ex, stop, ended));
  co_return;
}
} // namespace

TEST_CASE("executor: run returns with spawned tasks live; drain ends them after the stop") {
  // The web app's main() destroyed the executor while such a task was suspended; the I/O
  // backend's destructor then resumed it into the freed timer heap.
  env e;
  io::cancel_source stop;
  bool ended = false;
  exec::run(e.ex, spawn_and_return(e.ex, stop.token(), &ended), e.w);
  CHECK_EQ(e.ex.stats().live_tasks, 1u);
  CHECK(e.ex.armed_timers() > 0u);
  stop.request_cancel();
  exec::drain(e.ex, e.w);
  CHECK(ended);
  CHECK_EQ(e.ex.stats().live_tasks, 0u);
  CHECK_EQ(e.ex.armed_timers(), 0u);
}

namespace {
task<void> scope_owner(exec::executor& ex, io::cancel_token stop, bool* child_ended,
                       std::size_t* live_in_child) {
  exec::task_scope scope(ex);
  scope.spawn(stoppable_wait(ex, stop, child_ended));
  *live_in_child = ex.stats().live_tasks; // the owner only: the child is not counted
  co_await scope.join();
}
task<void> spawn_owner_and_return(exec::executor& ex, io::cancel_token stop, bool* child_ended,
                                  std::size_t* live_in_child) {
  ex.spawn(scope_owner(ex, stop, child_ended, live_in_child));
  co_return;
}
} // namespace

TEST_CASE("executor: drain waits for a scope's children through the spawned task that owns it") {
  // live_tasks counts executor::spawn only; drain covers a scope's children because their
  // owner, a spawned task, joins them before it ends.
  env e;
  io::cancel_source stop;
  bool child_ended = false;
  std::size_t live_in_child = 99;
  exec::run(e.ex, spawn_owner_and_return(e.ex, stop.token(), &child_ended, &live_in_child), e.w);
  CHECK_EQ(live_in_child, 1u);
  CHECK_EQ(e.ex.stats().live_tasks, 1u);
  stop.request_cancel();
  exec::drain(e.ex, e.w);
  CHECK(child_ended);
  CHECK_EQ(e.ex.stats().live_tasks, 0u);
  CHECK_EQ(e.ex.armed_timers(), 0u);
}

TEST_CASE("executor: destroying it with a timer armed is refused") {
  CHECK(testing::panics([] {
    auto e = std::make_unique<env>();
    io::cancel_source stop;
    bool ended = false;
    exec::run(e->ex, spawn_and_return(e->ex, stop.token(), &ended), e->w);
    e.reset(); // a task still waits on a deadline of this executor
    testing::exit_child(0);
  }));
}

namespace {
task<void> main_yield(exec::executor& ex, std::vector<std::string>& log) {
  exec::task_scope scope(ex);
  scope.spawn(yielder(ex, log, "x", 3));
  scope.spawn(yielder(ex, log, "y", 3));
  co_await scope.join();
}
} // namespace

TEST_CASE("executor: yield interleaves tasks fairly (FIFO)") {
  env e;
  std::vector<std::string> log;
  exec::run(e.ex, main_yield(e.ex, log), e.w);
  std::string joined;
  for (auto& s : log)
    joined += s + ",";
  CHECK_EQ(joined, "x0,y0,x1,y1,x2,y2,");
}

namespace {
task<void> cancellable_sleep(exec::executor& ex, io::cancel_token t, io::result<void>* out) {
  *out = co_await ex.sleep_for(seconds(100), t);
}
task<void> main_cancel(exec::executor& ex, io::result<void>* out, instant* finished) {
  exec::task_scope scope(ex);
  scope.spawn(cancellable_sleep(ex, scope.token(), out));
  co_await ex.sleep_for(milliseconds(5));
  scope.cancel();
  co_await scope.join();
  *finished = ex.now();
}
task<void> main_deadline(exec::executor& ex, io::result<void>* out) {
  io::cancel_source src;
  exec::executor::deadline dl(ex, src, ex.now() + milliseconds(7));
  *out = co_await ex.sleep_for(seconds(100), src.token());
}
} // namespace

TEST_CASE("executor: cancellation and deadlines end sleeps early") {
  env e;
  io::result<void> r;
  instant fin{};
  exec::run(e.ex, main_cancel(e.ex, &r, &fin), e.w);
  CHECK(!r && r.error() == io::error::canceled);
  CHECK(fin == instant{milliseconds(5).ns});
  io::result<void> r2;
  exec::run(e.ex, main_deadline(e.ex, &r2), e.w);
  CHECK(!r2 && r2.error() == io::error::canceled);
  CHECK(e.w.now() == instant{milliseconds(12).ns});
}

namespace {
task<void> abandoned_sleeper(exec::executor& ex) { co_await ex.sleep_for(seconds(1)); }
} // namespace

TEST_CASE("executor: destroying a sleeping task disarms its timer") {
  env e;
  {
    auto t = abandoned_sleeper(e.ex);
    t.handle().resume();
    CHECK(e.ex.next_timer() == instant{seconds(1).ns});
  }
  CHECK(e.ex.next_timer() == instant::max());
}

namespace {
// Simulates a long computation by advancing virtual time inside one resumption.
void compute(sim::world& w, duration d) {
  w.after(d, [] {});
  w.wait(instant::max());
}
task<void> busy(exec::executor& ex, sim::world& w) {
  compute(w, milliseconds(90)); // inside run, which does not measure it
  co_await ex.yield();          // from here on the executor resumes (and measures) this task
  compute(w, milliseconds(50));
}
} // namespace

TEST_CASE("executor: stall detection reports long resumptions, not a task's first step") {
  env e;
  static int hook_calls = 0;
  e.ex.set_stall_threshold(milliseconds(10), [](duration) noexcept { ++hook_calls; });
  exec::run(e.ex, busy(e.ex, e.w), e.w);
  CHECK(e.ex.stats().longest_resume < milliseconds(90));
  CHECK_EQ(e.ex.stats().stalls, 1u);
  CHECK_EQ(hook_calls, 1);
  CHECK(e.ex.stats().longest_resume >= milliseconds(50));
}

// --- when_any ----------------------------------------------------------------------------
#include <vtr/exec/when_any.hpp>

namespace {
task<void> sleep_tagged(exec::executor& ex, duration d, io::cancel_token t, int* finished) {
  auto r = co_await ex.sleep_for(d, t);
  if (r)
    ++*finished;
}
task<void> race_main(exec::executor& ex, std::size_t* winner, int* finished) {
  io::cancel_source src;
  *winner = co_await exec::when_any(src, sleep_tagged(ex, milliseconds(30), src.token(), finished),
                                    sleep_tagged(ex, milliseconds(10), src.token(), finished),
                                    sleep_tagged(ex, milliseconds(20), src.token(), finished));
}
} // namespace

TEST_CASE("executor: when_any returns the first finisher and cancels the rest") {
  env e;
  std::size_t winner = 99;
  int finished = 0;
  exec::run(e.ex, race_main(e.ex, &winner, &finished), e.w);
  CHECK_EQ(winner, 1u);
  CHECK_EQ(finished, 1);
  CHECK(e.w.now() == instant{milliseconds(10).ns});
}

// --- interrupt handoff ---------------------------------------------------------------------
#include <thread>
#include <vtr/exec/interrupt.hpp>

namespace {
task<void> irq_driver(exec::interrupt_source& irq, unsigned line, int n, std::vector<instant>* seen,
                      exec::executor& ex) {
  for (int i = 0; i < n; ++i) {
    auto r = co_await irq.wait(line);
    VTR_ASSERT(r.has_value());
    seen->push_back(ex.now());
  }
}
} // namespace

TEST_CASE("executor: simulated interrupts wake waiting drivers through the handoff") {
  env e;
  exec::interrupt_source irq(e.ex);
  std::vector<instant> a, b;
  // A simulated device raising interrupts from "interrupt context" (world callbacks).
  for (int i = 1; i <= 3; ++i) {
    e.w.after(milliseconds(i), [&irq] { irq.raise(0); });
    e.w.after(milliseconds(i) + microseconds(500), [&irq] { irq.raise(5); });
  }
  // Two raises on one line before the poll coalesce into one wakeup.
  e.w.after(milliseconds(4), [&irq] {
    irq.raise(0);
    irq.raise(0);
  });
  exec::run(e.ex, irq_driver(irq, 0, 4, &a, e.ex), e.w, irq);
  REQUIRE(a.size() == 4u);
  CHECK(a[0] == instant{milliseconds(1).ns});
  CHECK(a[3] == instant{milliseconds(4).ns});
  // Line 5 was raised with no waiter: the raise is latched for the next wait.
  exec::run(e.ex, irq_driver(irq, 5, 1, &b, e.ex), e.w, irq);
  CHECK_EQ(b.size(), 1u);
}

namespace {
task<void> irq_cancel(exec::interrupt_source& irq, io::cancel_token t, io::result<void>* out) {
  *out = co_await irq.wait(3, t);
}
task<void> irq_cancel_main(exec::executor& ex, exec::interrupt_source& irq, io::result<void>* out) {
  exec::task_scope s(ex);
  s.spawn(irq_cancel(irq, s.token(), out));
  co_await ex.sleep_for(milliseconds(1));
  s.cancel();
  co_await s.join();
}
} // namespace

TEST_CASE("executor: interrupt waits are cancelable") {
  env e;
  exec::interrupt_source irq(e.ex);
  io::result<void> r;
  exec::run(e.ex, irq_cancel_main(e.ex, irq, &r), e.w, irq);
  CHECK(!r && r.error() == io::error::canceled);
}

TEST_CASE("executor: interrupts raised from another thread are never lost") {
  // Stands in for a real interrupt on the host; run under TSan in CI.
  env e;
  exec::interrupt_source irq(e.ex);
  std::atomic<bool> stop{false};
  std::thread t([&] {
    while (!stop.load())
      irq.raise(1);
  });
  std::vector<instant> seen;
  auto drv = irq_driver(irq, 1, 1000, &seen, e.ex);
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(drv), &hook);
  while (!hook.done) {
    irq.poll();
    e.ex.run_ready(64);
  }
  stop = true;
  t.join();
  CHECK_EQ(seen.size(), 1000u);
}

namespace {
// A coroutine the test drives by hand: it runs at once, and the test destroys it while it
// is suspended (as an owner that abandons a task would).
struct manual {
  struct promise_type {
    manual get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { std::abort(); }
  };
  std::coroutine_handle<promise_type> h;
};

manual sleeps(exec::executor& ex, duration d, bool* ran) {
  co_await ex.sleep_for(d);
  *ran = true;
}
manual yields(exec::executor& ex, bool* ran) {
  co_await ex.yield();
  *ran = true;
}
} // namespace

TEST_CASE("executor: a coroutine destroyed after it was woken is not resumed") {
  // Its schedule node sat in the ready queue inside a freed frame: the executor resumed
  // freed memory (ASan: heap-use-after-free). The awaiter now takes it back.
  env e;
  bool ran = false;
  auto s = sleeps(e.ex, milliseconds(1), &ran);
  e.w.wait(e.ex.next_timer());
  CHECK_EQ(e.ex.fire_timers(), 1u); // posted, not yet run
  CHECK(e.ex.has_ready());
  s.h.destroy();
  CHECK(!e.ex.has_ready());
  CHECK_EQ(e.ex.run_ready(8), 0u);
  CHECK(!ran);

  auto y = yields(e.ex, &ran);
  CHECK(e.ex.has_ready());
  y.h.destroy();
  CHECK_EQ(e.ex.run_ready(8), 0u);
  CHECK(!ran);

  // The others in the queue keep their order.
  bool a = false, b = false;
  auto ya = yields(e.ex, &a);
  auto yd = yields(e.ex, &ran);
  auto yb = yields(e.ex, &b);
  yd.h.destroy();
  CHECK_EQ(e.ex.run_ready(8), 2u);
  CHECK(a && b && !ran);
  ya.h.destroy();
  yb.h.destroy();
}

namespace {
struct counting_source {
  std::size_t polls = 0;
  bool poll() noexcept {
    ++polls;
    return false;
  }
};
// Posts the caller, as an event does that somebody has set already.
struct woken_at_once {
  exec::executor& ex;
  exec::schedule_node node{};
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept {
    node.handle = h;
    ex.post(node);
  }
  void await_resume() const noexcept {}
};
task<void> woken_n(exec::executor& ex, int n) {
  for (int i = 0; i < n; ++i)
    co_await woken_at_once{ex};
}
std::size_t polls_with(exec::loop_config cfg) {
  env e;
  counting_source src;
  exec::run(e.ex, cfg, woken_n(e.ex, 100), e.w, src);
  return src.polls;
}
task<void> yield_n(exec::executor& ex, int n) {
  for (int i = 0; i < n; ++i)
    co_await ex.yield();
}
task<void> yielders(exec::executor& ex, int tasks, int n) {
  exec::task_scope scope(ex);
  for (int i = 0; i < tasks; ++i)
    scope.spawn(yield_n(ex, n));
  co_await scope.join();
}
std::size_t polls_while(int tasks, int n) {
  env e;
  counting_source src;
  exec::run(e.ex, yielders(e.ex, tasks, n), e.w, src);
  return src.polls;
}

// A clock that moves only when a task computes, and with the loop's waits.
struct computing {
  instant time{};
  [[nodiscard]] instant now() const noexcept { return time; }
  static bool poll() noexcept { return false; }
  void wait(instant deadline) noexcept { time = deadline; }
};
task<void> compute_and_yield(exec::executor& ex, computing& machine, const bool& stop) {
  while (!stop) {
    machine.time = machine.time + milliseconds(5);
    co_await ex.yield();
  }
}
task<void> latest_wake(exec::executor& ex, computing& machine, int tasks, duration& late,
                       bool& stop) {
  for (int i = 0; i < tasks; ++i)
    ex.spawn(compute_and_yield(ex, machine, stop));
  for (int i = 0; i < 20; ++i) {
    const instant due = machine.now() + milliseconds(1);
    co_await ex.sleep_until(due);
    late = std::max(late, machine.now() - due);
  }
  stop = true;
}
// The most that a sleep of 1 ms wakes late, beside `tasks` that yield every 5 ms.
duration latest_beside(int tasks) {
  computing machine;
  exec::executor ex{clock_ref(machine)};
  duration late{};
  bool stop = false; // the tasks read it until drain
  exec::run(ex, latest_wake(ex, machine, tasks, late, stop), machine);
  exec::drain(ex, machine);
  return late;
}
} // namespace

TEST_CASE("executor: a task that yields has the loop look at timers and sources before its next "
          "turn") {
  // Due after 1 ms, seen at 5, and behind the task's next step.
  CHECK(latest_beside(1) == milliseconds(9));
  CHECK(latest_beside(10) <= milliseconds(100)); // each has two turns
  CHECK(polls_while(1, 100) >= 100u);
}

TEST_CASE("executor: tasks that yield share a pass, up to its budget") {
  const std::size_t polls = polls_while(10, 100);
  CHECK(polls >= 100u); // no task has two turns in one pass
  CHECK(polls < 120u);  // and not a pass for each of the 1000 yields
}

TEST_CASE("executor: the loop's ready budget is the caller's choice") {
  // The budget was a constant inside event_loop: a caller could not change it.
  const std::size_t every = polls_with({.ready_budget = 1});
  const std::size_t batched = polls_with({});
  CHECK(every >= 100u); // a poll between every resumption
  CHECK(batched < 10u); // 100 turns in batches of 64
}

TEST_CASE("executor: posting a node twice is refused") {
  // A double post resumed the coroutine twice, the second time after it had moved on.
  CHECK(testing::panics([] {
    env e;
    exec::schedule_node n;
    e.ex.post(n);
    e.ex.post(n); // panics
    testing::exit_child(0);
  }));
}

namespace {
// Runs the executor's work at the current instant until nothing is ready; the resumptions.
std::uint64_t settle(exec::executor& ex) {
  const auto r0 = ex.stats().resumed;
  for (int i = 0; i < 1000 && (ex.fire_timers() > 0 || ex.run_ready(64) > 0);)
    ++i;
  return ex.stats().resumed - r0;
}
task<void> timed_sleep(exec::executor& ex, duration d, std::vector<std::int64_t>& woke) {
  if (co_await ex.sleep_for(d))
    woke.push_back(ex.now().ns);
}
// A periodic loop: `n` waits of `period` through io::pause_until, noting when each ends.
task<void> periodic(exec::executor& ex, duration period, int n, std::vector<std::int64_t>& at,
                    io::cancel_token stop) {
  for (int i = 0; i < n && !stop.requested(); ++i) {
    co_await io::pause_until(ex, ex.now() + period, stop);
    at.push_back(ex.now().ns);
  }
}
} // namespace

TEST_CASE("executor: arming never fails: 5000 sleeps and deadlines at once all fire on time") {
  // The heap was bounded (256 by default): past it a sleep completed at once with
  // no_buffer_space and a deadline did not arm (decision 0093).
  env e;
  constexpr int n = 5000;
  std::vector<std::int64_t> woke;
  for (int i = 0; i < n; ++i) // deadlines interleaved, so the heap reorders
    e.ex.spawn(timed_sleep(e.ex, milliseconds(1 + (i * 7919) % n), woke));
  std::vector<std::unique_ptr<io::cancel_source>> srcs;
  std::vector<std::unique_ptr<exec::executor::deadline>> dls;
  for (int i = 0; i < n; ++i) {
    srcs.push_back(std::make_unique<io::cancel_source>());
    dls.push_back(std::make_unique<exec::executor::deadline>(e.ex, *srcs.back(),
                                                             e.ex.now() + milliseconds(1 + i)));
  }
  CHECK_EQ(e.ex.armed_timers(), static_cast<std::size_t>(2 * n));
  while (e.ex.next_timer() != instant::max()) {
    e.w.wait(e.ex.next_timer());
    settle(e.ex);
  }
  REQUIRE(woke.size() == static_cast<std::size_t>(n));
  bool on_time = true;
  for (std::size_t i = 0; i < woke.size(); ++i)
    on_time = on_time && woke[i] == milliseconds(static_cast<std::int64_t>(i) + 1).ns;
  CHECK(on_time); // each at its own deadline, in deadline order
  bool all_expired = true;
  for (std::size_t i = 0; i < dls.size(); ++i)
    all_expired = all_expired && dls[i]->expired() && srcs[i]->token().requested();
  CHECK(all_expired);
  CHECK_EQ(e.ex.stats().live_tasks, 0u);
}

TEST_CASE("executor: pause_until waits out every period, and cancellation ends it at once") {
  env e;
  std::vector<std::int64_t> at;
  io::cancel_source stop;
  e.ex.spawn(periodic(e.ex, milliseconds(100), 3, at, stop.token()));
  CHECK_EQ(settle(e.ex), 0u); // parked on its timer: nothing to run
  while (e.ex.next_timer() != instant::max()) {
    e.w.wait(e.ex.next_timer());
    settle(e.ex);
  }
  REQUIRE(at.size() == 3u);
  CHECK_EQ(at[0], milliseconds(100).ns);
  CHECK_EQ(at[2], milliseconds(300).ns);
  // Canceled mid-wait: it returns at once, and the loop sees its token.
  at.clear();
  e.ex.spawn(periodic(e.ex, seconds(10), 5, at, stop.token()));
  stop.request_cancel();
  settle(e.ex);
  CHECK_EQ(at.size(), 1u);
  CHECK(e.ex.next_timer() == instant::max());
  CHECK_EQ(e.ex.stats().live_tasks, 0u);
}

TEST_CASE("executor: within ends a sleep at its limit, and leaves no timer armed") {
  env e;
  const auto rest = [](exec::executor& ex, duration nap, io::error& how,
                       std::int64_t& at) -> task<void> {
    const auto rested = co_await io::within(
        ex, milliseconds(100), [&](io::cancel_token stop) { return ex.sleep_for(nap, stop); });
    how = rested ? io::error{} : rested.error();
    at = ex.now().ns;
  };
  const auto run = [&](duration nap, io::error& how, std::int64_t& at) {
    e.ex.spawn(rest(e.ex, nap, how, at));
    CHECK_EQ(e.ex.armed_timers(), 2u); // the sleep's and the limit's
    while (e.ex.next_timer() != instant::max()) {
      e.w.wait(e.ex.next_timer());
      settle(e.ex);
    }
    CHECK_EQ(e.ex.stats().live_tasks, 0u);
  };
  io::error how{};
  std::int64_t at = 0;
  run(seconds(10), how, at);
  CHECK(how == io::error::timed_out);
  CHECK_EQ(at, milliseconds(100).ns);
  run(milliseconds(30), how, at);
  CHECK(how == io::error{});
  CHECK_EQ(at, milliseconds(130).ns);
}

TEST_CASE("executor: raising an interrupt line past max_lines panics") {
  // The shift by 64 or more was undefined behaviour: on x86 it raised line `line % 64`.
  CHECK(testing::panics([] {
    env e;
    exec::interrupt_source irq(e.ex);
    irq.raise(exec::interrupt_source::max_lines);
  }));
  CHECK(testing::holds_in_child([] {
    env e;
    exec::interrupt_source irq(e.ex);
    irq.raise(exec::interrupt_source::max_lines - 1);
    return irq.pending();
  }));
}

TEST_CASE("executor: polling an interrupt source with nothing raised does not exchange") {
  // poll() took the word with a locked exchange on every pass of the loop. The plain load
  // cannot be observed from here, so this checks the behaviour around it: nothing raised,
  // nothing claimed; a raise after that is still seen.
  env e;
  exec::interrupt_source irq(e.ex);
  CHECK(!irq.poll());
  CHECK_EQ(irq.polls(), 0u);
  irq.raise(3);
  CHECK(irq.poll());
  CHECK(!irq.pending());
  CHECK(!irq.poll());
}

namespace {
// Moves `from` into its frame as its first statement, as http::serve's connection tasks
// take the accept loop's stream, then suspends.
task<void> takes_then_yields(exec::executor& ex, std::string&& from, std::string* seen) {
  std::string mine = std::move(from);
  *seen = mine;
  co_await ex.yield();
}
// task_scope::spawn's half: whether the child had taken `given` when spawn returned.
task<void> scope_takes(exec::executor& ex, std::string* seen, bool* taken) {
  exec::task_scope scope(ex);
  std::string given = "scoped";
  const bool started = scope.spawn(takes_then_yields(ex, std::move(given), seen));
  // Reading `given` after the move is the check: the child must have taken it already.
  *taken = started && given.empty() && *seen == "scoped"; // NOLINT(bugprone-use-after-move)
  co_await scope.join();
}
} // namespace

TEST_CASE("executor: spawn and task_scope::spawn run the task to its first suspension before "
          "they return") {
  // http::spawner relies on it: a task handed a reference has moved what it refers to
  // before the spawn returns, so the caller's object can go.
  env e;
  std::string seen;
  {
    std::string given = "spawned";
    CHECK(e.ex.spawn(takes_then_yields(e.ex, std::move(given), &seen)));
    CHECK_EQ(seen, std::string("spawned"));
    CHECK(given.empty()); // NOLINT(bugprone-use-after-move): the check that it was taken
  }
  CHECK_EQ(e.ex.stats().live_tasks, 1u);
  exec::drain(e.ex, e.w);
  CHECK_EQ(e.ex.stats().live_tasks, 0u);
  bool taken = false;
  exec::run(e.ex, scope_takes(e.ex, &seen, &taken), e.w);
  CHECK(taken);
}
