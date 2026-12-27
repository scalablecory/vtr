// exec::run for a result, for sources that cannot sleep and for simulated ones (run.hpp).
#include <coroutine>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vtr/exec/run.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;

namespace {

// A device that answers some time after it is asked, one question at a time. `awaiter` gives
// the device's own time of the answer.
struct bell {
  struct awaiter {
    bell* of;
    duration takes;
    bool await_ready() noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      of->waiter = h;
      of->due = of->now + takes;
    }
    instant await_resume() noexcept { return of->now; }
  };
  awaiter ring(duration takes) noexcept { return {this, takes}; }

  bool poll() noexcept {
    ++polls;
    if (!waiter || now < due)
      return false;
    due = instant::max();
    std::exchange(waiter, {}).resume();
    return true;
  }

  std::coroutine_handle<> waiter{};
  instant now{}, due = instant::max();
  unsigned polls = 0;
};
// The simulated one, whose time the caller moves.
struct simulated_bell : bell {
  [[nodiscard]] instant next_due() const noexcept { return due; }
  void advance_to(instant to) noexcept {
    if (to > now)
      now = to;
  }
};
// A real one: its time goes on of itself, a millisecond with each look at it.
struct real_bell : bell {
  bool poll() noexcept {
    now += milliseconds(1);
    return bell::poll();
  }
};
static_assert(exec::simulated_source<simulated_bell> && !exec::simulated_source<real_bell>);

struct env {
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
};

// The clock of a machine that nothing puts to sleep: each reading is a microsecond later.
struct ticking {
  mutable instant at{};
  [[nodiscard]] instant now() const noexcept { return at += microseconds(1); }
};

task<std::int64_t> rings(bell& b, int times) {
  std::int64_t last = 0;
  for (int i = 0; i < times; ++i)
    last = (co_await b.ring(milliseconds(10))).ns;
  co_return last;
}
task<int> answers(int with) { co_return with; }
task<void> waits_for_nothing() { co_await std::suspend_always{}; }

// One that ends a run that goes on for ever. Its poll() is a call for the compiler, too.
struct patient_bell : real_bell {
  [[gnu::noinline]] bool poll() noexcept {
    if (polls > 1000)
      vtr::panic("run goes on after the end of its task");
    return real_bell::poll();
  }
};
// It also sleeps, for the form with a blocking source.
struct sleeping_bell : patient_bell {
  void wait(instant) noexcept {}
};
task<void> notes_a_ring(bell& b, std::int64_t& out) {
  out = (co_await b.ring(milliseconds(10))).ns;
}
// Functions with nothing of their own on the stack: Clang puts the task's frame there.
[[gnu::noinline]] void run_alone(patient_bell& b, std::int64_t& out) {
  exec::run(notes_a_ring(b, out), b);
}
[[gnu::noinline]] void run_awake(exec::executor& ex, patient_bell& b, std::int64_t& out) {
  exec::run(ex, notes_a_ring(b, out), b);
}
[[gnu::noinline]] void run_asleep(exec::executor& ex, sleeping_bell& b, patient_bell& beside,
                                  std::int64_t& out) {
  exec::run<void>(ex, notes_a_ring(b, out), b, beside);
}

template <class F>
bool panics_saying(std::string_view what, F call) {
  const auto [died, text] = testing::panics_with(call);
  return died && text.contains(what);
}

} // namespace

TEST_CASE("run: gives back what the task returned, with and without sources") {
  CHECK_EQ(exec::run(answers(7)), 7);
  env e;
  CHECK_EQ(exec::run(e.ex, answers(8)), 8);
  CHECK_EQ(exec::run(e.ex, answers(9), e.world), 9);
  const auto boxed = [](int n) -> task<std::unique_ptr<int>> {
    co_return std::make_unique<int>(n);
  };
  CHECK_EQ(*exec::run(boxed(3)), 3); // a result that can only be moved
}

TEST_CASE("run: without an executor a simulated source's time goes on to what is due") {
  simulated_bell b;
  CHECK_EQ(exec::run(rings(b, 3), b), milliseconds(30).ns);
  CHECK(b.polls < 10); // from one to the next, not round and round
}

TEST_CASE("run: two simulated sources without an executor keep one time") {
  simulated_bell near, far;
  const auto both = [](bell& a, bell& b) -> task<std::int64_t> {
    co_await a.ring(milliseconds(30));
    co_return (co_await b.ring(milliseconds(5))).ns;
  };
  CHECK_EQ(exec::run(both(near, far), near, far), milliseconds(35).ns);
}

TEST_CASE("run: a real source without an executor is asked until it answers") {
  real_bell b;
  CHECK_EQ(exec::run(rings(b, 2), b), milliseconds(20).ns);
  simulated_bell beside; // it is never asked, and keeps nobody from waiting
  CHECK_EQ(exec::run(rings(b, 1), b, beside), milliseconds(30).ns);
}

TEST_CASE("run: ends when its task has ended, with the task's frame on the stack") {
  std::int64_t at = 0;
  patient_bell alone;
  run_alone(alone, at);
  CHECK_EQ(at, milliseconds(10).ns);
}

TEST_CASE("run: with an executor it ends when its task has ended, with the frame on the stack") {
  ticking clock;
  exec::executor ex{time::clock_ref(clock)};
  std::int64_t at = 0;
  patient_bell awake;
  run_awake(ex, awake, at);
  CHECK_EQ(at, milliseconds(10).ns);
  at = 0;
  sleeping_bell asleep;
  patient_bell beside;
  run_asleep(ex, asleep, beside, at);
  CHECK_EQ(at, milliseconds(10).ns);
}

TEST_CASE("run: with an executor a simulated source keeps the executor's time") {
  env e;
  simulated_bell b;
  const auto after_a_nap = [](exec::executor& ex, bell& on) -> task<std::int64_t> {
    co_await ex.sleep_for(seconds(1));
    const auto at = co_await on.ring(milliseconds(10)); // from now, not from the bell's last time
    CHECK_EQ(at.ns, ex.now().ns);
    co_return at.ns;
  };
  CHECK_EQ(exec::run(e.ex, after_a_nap(e.ex, b), e.world, b), milliseconds(1010).ns);
}

TEST_CASE("run: a task without a result moves a simulated source's time as well") {
  env e;
  simulated_bell b;
  std::int64_t at = 0;
  const auto notes = [](bell& on, std::int64_t& out) -> task<void> {
    out = (co_await on.ring(milliseconds(10))).ns;
  };
  exec::run(e.ex, notes(b, at), e.world, b);
  CHECK_EQ(at, milliseconds(10).ns);
  exec::run(notes(b, at), b);
  CHECK_EQ(at, milliseconds(20).ns);
}

TEST_CASE("run: a source's time is the executor's when the task starts, too") {
  env e;
  e.world.wait(instant{} + seconds(5));
  simulated_bell b;
  CHECK_EQ(exec::run(e.ex, rings(b, 1), e.world, b), milliseconds(5010).ns);
}

TEST_CASE("run: with an executor and no source that sleeps, timers and real sources go on") {
  ticking clock;
  exec::executor ex{time::clock_ref(clock)};
  real_bell b;
  const auto limited = [](exec::executor& time, bell& on) -> task<bool> {
    const auto slept = co_await io::within(time, milliseconds(1), [&](io::cancel_token stop) {
      return time.sleep_for(seconds(9), stop);
    });
    co_await on.ring(milliseconds(2));
    co_return !slept && slept.error() == io::error::timed_out;
  };
  CHECK(exec::run(ex, limited(ex, b), b));
}

TEST_CASE("run: a simulated source's time goes on beside a task that never waits") {
  ticking clock;
  exec::executor ex{time::clock_ref(clock)};
  simulated_bell b;
  bool rung = false;
  const auto busy = [](exec::executor& on, const bool& until) -> task<int> {
    int turns = 0;
    while (!until && turns < 100'000)
      co_await on.yield(), ++turns;
    co_return turns;
  };
  const auto rings_once = [](bell& on, bool& done) -> task<void> {
    co_await on.ring(milliseconds(10));
    done = true;
  };
  CHECK(ex.spawn(rings_once(b, rung)));
  CHECK(exec::run(ex, busy(ex, rung), b) < 100'000);
  CHECK(rung);
}

TEST_CASE("run: a task that waits for nothing panics when every source is simulated") {
  constexpr std::string_view text = "nothing is due in any of its simulated sources";
  CHECK(panics_saying(text, [] {
    simulated_bell b;
    exec::run(waits_for_nothing(), b);
  }));
  CHECK(panics_saying(text, [] {
    env e;
    simulated_bell b;
    exec::run(e.ex, waits_for_nothing(), b);
  }));
  // A world says it in its own words.
  CHECK(panics_saying("nothing can happen any more in the simulated world", [] {
    env e;
    simulated_bell b;
    exec::run(e.ex, waits_for_nothing(), e.world, b);
  }));
}

TEST_CASE("run: an exception that leaves the task panics, a caught one does not") {
  const auto throws = [](bool caught) -> task<int> {
    try {
      throw std::runtime_error("no chip");
    } catch (const std::runtime_error&) {
      if (!caught)
        throw;
    }
    co_return 1;
  };
  CHECK_EQ(exec::run(throws(true)), 1);
  CHECK(panics_saying("exception escaped the detached task exec::run",
                      [&] { (void)exec::run(throws(false)); }));
}
