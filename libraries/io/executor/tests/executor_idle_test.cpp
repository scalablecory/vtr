// When the loop sleeps: never while there is work that it could have seen, and after one pass,
// not two. The sources are played. Work that a task, a timer or another source gives to one
// stays in it until its poll(), and the place where the loop sleeps looks for what was left.
#include <algorithm>
#include <array>
#include <cstdint>
#include <random>
#include <utility>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;

namespace {
// Work for one source, and who waits until it is done.
struct job {
  std::coroutine_handle<> waits;
  exec::schedule_node* node = nullptr; // the waiter's, in its frame
};

// Does in poll() what it was given before, and wakes who waits: in poll() itself as a driver
// does, or by a post as `sync` does.
struct worker {
  exec::executor* ex = nullptr;
  bool posts = false;
  bool tells = true; // false: a source that only posts may say that it had nothing
  std::vector<job> given;
  std::size_t done = 0;

  bool poll() noexcept {
    if (given.empty())
      return false;
    const job next = given.front();
    given.erase(given.begin());
    ++done;
    if (next.waits && posts) {
      next.node->handle = next.waits;
      ex->post(*next.node);
    } else if (next.waits) {
      next.waits.resume();
    }
    return tells;
  }
  void give() { given.push_back({nullptr, nullptr}); }

  struct awaiter {
    worker* of;
    exec::schedule_node node{};
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) { of->given.push_back({h, &node}); }
    void await_resume() const noexcept {}
  };
  [[nodiscard]] awaiter work() noexcept { return {this}; }
};

// The place where the loop sleeps. Its clock moves in wait() alone. `first` is polled with it,
// before the loop's others.
struct bed {
  instant time{};
  worker first, second, third;
  exec::executor* ex = nullptr;
  std::size_t sleeps = 0;
  std::size_t slept_on_work = 0;
  std::size_t deadlines_missed = 0; // a sleep with no end, or one that another event ended

  [[nodiscard]] instant now() const noexcept { return time; }
  bool poll() noexcept { return first.poll(); }
  void wait(instant deadline) noexcept {
    ++sleeps;
    if (!first.given.empty() || !second.given.empty() || !third.given.empty() || ex->has_ready())
      ++slept_on_work;
    if (deadline == instant::max()) {
      ++deadlines_missed;
      VTR_ASSERT(deadlines_missed < 100); // nothing ever ends this sleep
      return;
    }
    time = std::max(time, deadline);
  }
};
struct world {
  bed at;
  exec::executor ex{clock_ref(at)};
  world() {
    at.ex = &ex;
    for (worker* each : {&at.first, &at.second, &at.third})
      each->ex = &ex;
  }
  void run(task<void> work) { exec::run(ex, std::move(work), at, at.second, at.third); }
};

task<void> gives_then_sleeps(world& all, worker& to) {
  co_await all.ex.sleep_for(milliseconds(1));
  to.give();
  co_await all.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("executor: what a task gives to a source is done before the loop sleeps") {
  for (const int which : {0, 1, 2}) {
    world all;
    worker& to = *std::array{&all.at.first, &all.at.second, &all.at.third}[std::size_t(which)];
    all.run(gives_then_sleeps(all, to));
    CHECK_EQ(to.done, 1u);
    CHECK_EQ(all.at.slept_on_work, 0u);
    CHECK_EQ(all.at.sleeps, 2u);
  }
}

namespace {
// A timer's callback that gives work, as a cancellation does when a deadline passes.
struct giving_timer : exec::timer {
  worker* to;
  explicit giving_timer(worker& gets) : to(&gets) {
    on_fire = [](exec::timer* self) noexcept { static_cast<giving_timer*>(self)->to->give(); };
  }
};
} // namespace

TEST_CASE("executor: what a timer gives to a source is done before the loop sleeps") {
  world all;
  giving_timer early(all.at.first);
  giving_timer late(all.at.third);
  all.ex.arm(early, instant{milliseconds(1).ns});
  all.ex.arm(late, instant{milliseconds(2).ns});
  all.run([](exec::executor& ex) -> task<void> { co_await ex.sleep_for(milliseconds(3)); }(all.ex));
  CHECK_EQ(all.at.first.done, 1u);
  CHECK_EQ(all.at.third.done, 1u);
  CHECK_EQ(all.at.slept_on_work, 0u);
  CHECK_EQ(all.at.sleeps, 3u);
}

namespace {
task<void> passes_on(world& all, worker& woken_by, worker& to) {
  co_await all.ex.sleep_for(milliseconds(1));
  co_await woken_by.work(); // runs on inside its poll()
  to.give();
  co_await all.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("executor: a task that a source wakes gives to one polled before it or after it") {
  for (const bool backward : {false, true}) {
    world all;
    worker& from = backward ? all.at.third : all.at.first;
    worker& to = backward ? all.at.first : all.at.third;
    all.run(passes_on(all, from, to));
    CHECK_EQ(to.done, 1u);
    CHECK_EQ(all.at.slept_on_work, 0u);
    CHECK_EQ(all.at.sleeps, 2u);
  }
}

TEST_CASE(
    "executor: a task that a source posts runs before the loop sleeps, whatever poll() says") {
  for (const bool tells : {false, true}) {
    world all;
    all.at.third.posts = true;
    all.at.third.tells = tells;
    all.run(passes_on(all, all.at.third, all.at.first));
    CHECK_EQ(all.at.first.done, 1u);
    CHECK_EQ(all.at.slept_on_work, 0u);
    CHECK_EQ(all.at.sleeps, 2u);
  }
}

namespace {
// Ends the loop from inside a poll() that says it had nothing.
struct ender {
  bool* over;
  int after;
  bool poll() noexcept {
    if (--after == 0)
      *over = true;
    return false;
  }
};
} // namespace

TEST_CASE("executor: the loop does not sleep when its last poll made it done") {
  world all;
  bool over = false;
  ender last{&over, 1};
  exec::event_loop(all.ex, [&] { return over; }, all.at, last);
  CHECK_EQ(all.at.sleeps, 0u);
  CHECK_EQ(all.ex.stats().loop_iterations, 1u);
}

namespace {
// A core's idle: it sleeps only when no line is raised, as a platform does with interrupts off.
struct idle {
  bed* at;
  exec::interrupt_source* lines;
  std::size_t kept_awake = 0;
  bool poll() noexcept { return lines->poll(); }
  void wait(instant deadline) noexcept {
    if (lines->pending())
      ++kept_awake;
    else
      at->wait(deadline);
  }
};
// The interrupt that comes after the line was looked at: this source is polled later.
struct late_interrupt {
  exec::interrupt_source* lines;
  int after;
  bool poll() noexcept {
    if (--after == 0)
      lines->raise(3);
    return false;
  }
};
task<void> hears(exec::interrupt_source& lines, std::size_t& heard) {
  (void)co_await lines.wait(3);
  ++heard;
}
} // namespace

TEST_CASE("executor: an interrupt between the last poll and the sleep is served without a sleep") {
  world all;
  exec::interrupt_source lines(all.ex);
  idle core{&all.at, &lines};
  late_interrupt device{&lines, 1};
  std::size_t heard = 0;
  exec::run(all.ex, hears(lines, heard), core, device);
  CHECK_EQ(heard, 1u);
  CHECK_EQ(core.kept_awake, 1u);
  CHECK_EQ(all.at.sleeps, 0u);
}

namespace {
// Arms a timer that is due already, after the loop looked at the timers, and says that it had
// nothing.
struct arms_late {
  exec::executor* ex;
  giving_timer* due;
  bool poll() noexcept {
    if (due != nullptr)
      ex->arm(*std::exchange(due, nullptr), ex->now());
    return false;
  }
};
} // namespace

TEST_CASE("executor: a timer armed after the timers were looked at ends the sleep at once") {
  world all;
  giving_timer due(all.at.first);
  arms_late last{&all.ex, &due};
  exec::event_loop(all.ex, [&] { return all.at.first.done == 1; }, all.at, last);
  CHECK_EQ(all.at.time.ns, 0);           // no sleep was longer than asked
  CHECK_EQ(all.at.deadlines_missed, 0u); // and none had no end
}

TEST_CASE("executor: each sleep has one pass before it, not a second that finds nothing") {
  world all;
  all.run([](exec::executor& ex) -> task<void> {
    for (int i = 0; i < 100; ++i)
      co_await ex.sleep_for(milliseconds(1));
  }(all.ex));
  CHECK_EQ(all.at.sleeps, 100u);
  CHECK(all.ex.stats().loop_iterations <= 101u);
}

namespace {
// The loop that goes round once more after every pass that did anything: slow, and plainly
// right. What tasks do and when is the same with both.
template <class Done>
void careful_loop(world& all, Done done) {
  while (!done()) {
    ++all.ex.mutable_stats().loop_iterations;
    bool any = all.ex.fire_timers() > 0;
    any |= all.ex.run_ready(64) > 0;
    any |= all.at.poll();
    any |= all.at.second.poll();
    any |= all.at.third.poll();
    if (any || all.ex.has_ready())
      continue;
    if (done())
      return;
    all.at.wait(all.ex.next_timer());
  }
}

struct history {
  std::vector<std::uint64_t> steps; // who did what, and when
  std::size_t passes = 0;
  std::size_t slept_on_work = 0;
  std::size_t sleeps = 0;
  bool operator==(const history& other) const { return steps == other.steps; }
};

task<void> anything(world& all, std::uint64_t seed, std::uint64_t name, history& out) {
  std::mt19937_64 dice(seed * 1000 + name);
  const std::array<worker*, 3> workers{&all.at.first, &all.at.second, &all.at.third};
  co_await all.ex.yield();
  for (int step = 0; step < 30; ++step) {
    const std::uint64_t choice = dice() % 6;
    worker& one = *workers[dice() % 3];
    out.steps.push_back(name << 60 | choice << 56 | std::uint64_t(all.at.time.ns));
    switch (choice) {
    case 0:
      one.give();
      break;
    case 1:
      co_await one.work();
      break;
    case 2:
      co_await all.ex.yield();
      break;
    case 3:
      co_await all.ex.sleep_for(microseconds(std::int64_t(dice() % 3) * 250)); // also none
      break;
    default:
      co_await all.ex.sleep_for(microseconds(250));
    }
  }
}
history one_run(std::uint64_t seed, bool careful) {
  world all;
  all.at.third.posts = seed % 2 == 0;
  history out;
  const std::uint64_t tasks = 1 + seed % 5;
  for (std::uint64_t name = 0; name < tasks; ++name)
    all.ex.spawn(anything(all, seed, name, out));
  const auto done = [&] { return all.ex.stats().live_tasks == 0; };
  if (careful)
    careful_loop(all, done);
  else
    exec::event_loop(all.ex, done, all.at, all.at.second, all.at.third);
  out.passes = all.ex.stats().loop_iterations;
  out.slept_on_work = all.at.slept_on_work;
  out.sleeps = all.at.sleeps;
  return out;
}
} // namespace

TEST_CASE("executor: tasks do the same at the same times as with a loop that looks twice") {
  std::size_t fewer = 0;
  std::size_t sleeps = 0;
  for (std::uint64_t seed = 0; seed < 300; ++seed) {
    const history slow = one_run(seed, true);
    const history fast = one_run(seed, false);
    REQUIRE(slow.steps.size() >= 30u);
    REQUIRE(fast == slow);
    CHECK_EQ(fast.slept_on_work, 0u);
    CHECK_EQ(fast.sleeps, slow.sleeps);
    CHECK(fast.passes <= slow.passes);
    fewer += slow.passes - fast.passes;
    sleeps += fast.sleeps;
  }
  CHECK(sleeps > 1000u);
  CHECK(fewer * 2 > sleeps); // what the second look cost
}
