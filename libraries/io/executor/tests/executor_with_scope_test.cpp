// exec::with_scope: what it waits for, what it gives, how it stops, and what is left when it
// is refused memory or destroyed (with_scope.hpp).
#include <coroutine>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using time::milliseconds;
using frames_type = vtr::testing::counting_frames;

namespace {

struct fixture {
  sim::world world;
  exec::executor ex{time::clock_ref(world)};
  std::vector<int> log; // what ended, and -n for what was asked to stop
  void run(task<void> work) { exec::run(ex, std::move(work), world); }
  [[nodiscard]] std::int64_t now_ms() { return (ex.now() - time::instant{}).ns / 1'000'000; }
};

// Ends after `ms` and is logged as `ms`, or as `-ms` when it was asked to stop.
task<void> tick(fixture& f, int ms, io::cancel_token stop) {
  const auto slept = co_await f.ex.sleep_for(milliseconds(ms), stop);
  f.log.push_back(slept ? ms : -ms);
}
task<void> fails(fixture& f, int ms, const char* why) {
  co_await f.ex.sleep_for(milliseconds(ms));
  throw std::runtime_error(why);
}
// Takes 5 ms to stop once it is asked.
task<void> stops_slowly(fixture& f, io::cancel_token stop) {
  (void)co_await f.ex.sleep_for(milliseconds(1000), stop);
  co_await f.ex.sleep_for(milliseconds(5));
  f.log.push_back(0);
}

task<int> starts_three(fixture& f, exec::open_scope& scope) {
  for (const int ms : {30, 10, 20}) {
    scope.start(tick(f, ms, scope.token()));
    co_await f.ex.sleep_for(milliseconds(1));
  }
  CHECK_EQ(scope.live(), 3u); // not the task that this is
  co_return 42;
}
} // namespace

TEST_CASE("with_scope gives what the call's task returned, when all that it started has ended") {
  fixture f;
  int got = 0;
  f.run([](fixture& all, int& out) -> task<void> {
    out = co_await exec::with_scope(
        [&](exec::open_scope& scope) { return starts_three(all, scope); });
    CHECK_EQ(all.log, (std::vector<int>{10, 20, 30}));
    CHECK_EQ(all.now_ms(), 30);
  }(f, got));
  CHECK_EQ(got, 42);
}

TEST_CASE("with_scope takes a call that starts tasks itself and returns nothing") {
  fixture f;
  f.run([](fixture& all) -> task<void> {
    co_await exec::with_scope([&](exec::open_scope& scope) {
      CHECK_EQ(scope.live(), 0u);
      scope.start(tick(all, 2, scope.token()));
      scope.start(tick(all, 1, scope.token()));
      CHECK_EQ(scope.live(), 2u);
    });
    CHECK_EQ(all.log, (std::vector<int>{1, 2}));
  }(f));
}

namespace {
task<int> ready(int n) { co_return n; }
task<void> nothing_to_do() { co_return; }
} // namespace

TEST_CASE("with_scope goes on at once when nothing in it waits") {
  int done = 0;
  start_detached([](int& out) -> task<void> {
    co_await exec::with_scope([](exec::open_scope&) {});
    out = 1;
    out += co_await exec::with_scope([](exec::open_scope& scope) {
      scope.start(nothing_to_do());
      CHECK_EQ(scope.live(), 0u);
      return ready(41);
    });
  }(done));
  CHECK_EQ(done, 42);
}

namespace {
// Starts itself again below, twice, down to nothing.
task<void> branch(fixture& f, exec::open_scope& scope, int height) {
  co_await f.ex.sleep_for(milliseconds(1));
  if (height != 0)
    for (int i = 0; i < 2; ++i)
      scope.start(branch(f, scope, height - 1));
  f.log.push_back(height);
}
} // namespace

TEST_CASE("a task in a scope starts others, which outlive it and are waited for") {
  fixture f;
  f.run([](fixture& all) -> task<void> {
    co_await exec::with_scope([&](exec::open_scope& scope) { scope.start(branch(all, scope, 3)); });
    CHECK_EQ(all.log.size(), 15u);
    CHECK_EQ(all.now_ms(), 4);
  }(f));
}

namespace {
enum class who { started, the_task, the_call };
task<void> just_fails(fixture& f) { return fails(f, 3, "first"); }

task<void> with_a_failure(fixture& f, who thrower, std::string& thrown) {
  try {
    if (thrower == who::the_task)
      co_await exec::with_scope([&](exec::open_scope& scope) {
        scope.start(stops_slowly(f, scope.token()));
        return just_fails(f);
      });
    else
      co_await exec::with_scope([&](exec::open_scope& scope) {
        scope.start(stops_slowly(f, scope.token()));
        scope.start(fails(f, 7, "second")); // it listens to no token
        if (thrower == who::the_call)
          throw std::runtime_error("first");
        scope.start(just_fails(f));
      });
  } catch (const std::runtime_error& e) {
    thrown = e.what();
  }
  CHECK_EQ(f.log, std::vector<int>{0}); // the slow one has ended
}
} // namespace

TEST_CASE("a failure in a scope stops the others and is thrown when all have ended, the first") {
  const std::pair<who, std::int64_t> cases[] = {
      {who::started, 8}, {who::the_task, 8}, {who::the_call, 7}};
  for (const auto& [thrower, ends_ms] : cases) {
    fixture f;
    std::string thrown;
    f.run(with_a_failure(f, thrower, thrown));
    CHECK_EQ(thrown, std::string("first"));
    CHECK_EQ(f.now_ms(), ends_ms);
  }
}

namespace {
task<void> cancels_after(fixture& f, int ms, exec::open_scope& scope) {
  co_await f.ex.sleep_for(milliseconds(ms));
  scope.cancel();
}
} // namespace

TEST_CASE("a scope that is stopped, by itself or from outside, ends normally") {
  fixture f;
  f.run([](fixture& all) -> task<void> {
    co_await exec::with_scope([&](exec::open_scope& scope) {
      scope.start(tick(all, 5, scope.token()));
      scope.start(tick(all, 50, scope.token()));
      return cancels_after(all, 10, scope);
    });
    CHECK_EQ(all.log, (std::vector<int>{5, -50}));
    all.log.clear();

    io::cancel_source quit;
    const exec::executor::deadline at(all.ex, quit, all.ex.now() + milliseconds(10));
    co_await exec::with_scope(quit.token(), [&](exec::open_scope& scope) {
      scope.start(tick(all, 5, scope.token()));
      scope.start(tick(all, 50, scope.token()));
    });
    CHECK_EQ(all.log, (std::vector<int>{5, -50}));
    all.log.clear();

    // Stopped before it began: the call runs all the same, and its tasks are told.
    const int got = co_await exec::with_scope(quit.token(), [&](exec::open_scope& scope) {
      CHECK(scope.token().requested());
      scope.start(tick(all, 50, scope.token()));
      return ready(7);
    });
    CHECK_EQ(got, 7);
    CHECK_EQ(all.log, std::vector<int>{-50});
  }(f));
}

namespace {
task<void> framed_tick(std::allocator_arg_t, frames_type&, fixture& f, io::cancel_token stop) {
  (void)co_await f.ex.sleep_for(milliseconds(100), stop);
}
task<int> framed_starter(std::allocator_arg_t, frames_type& frames, fixture& f,
                         exec::open_scope& scope) {
  for (int i = 0; i < 3; ++i) {
    scope.start(std::allocator_arg, frames,
                framed_tick(std::allocator_arg, frames, f, scope.token()));
    co_await f.ex.sleep_for(milliseconds(1));
  }
  co_return 3;
}
// Its own frame, the starter's and the one around it, and two for each task: 9.
task<void> framed_scope(std::allocator_arg_t, frames_type& frames, fixture& f, bool& refused) {
  try {
    const int got =
        co_await exec::with_scope(std::allocator_arg, frames, {}, [&](exec::open_scope& scope) {
          return framed_starter(std::allocator_arg, frames, f, scope);
        });
    CHECK_EQ(got, 3);
  } catch (const out_of_space&) {
    refused = true;
  }
}
} // namespace

TEST_CASE("a scope takes its frames from the memory it is given; one refused ends it and is "
          "thrown") {
  for (std::size_t given = 1; given <= 9; ++given) {
    fixture f;
    frames_type frames;
    frames.refuse_after = given;
    frames.refusals = 1;
    bool refused = false;
    f.run(framed_scope(std::allocator_arg, frames, f, refused));
    CHECK_EQ(refused, given < 9);
    CHECK_EQ(frames.refused, given < 9 ? 1u : 0u);
    CHECK_EQ(frames.allocations, given < 9 ? frames.allocations : 9u);
    CHECK_EQ(frames.in_use(), 0u);
    CHECK_EQ(f.ex.armed_timers(), 0u);
    // At the third start at the latest, and then nobody waits out the 100 ms.
    CHECK_EQ(f.now_ms() < 100, given < 9);
  }
}

namespace {
struct event {
  std::coroutine_handle<> waiter;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiter = h; }
  void await_resume() noexcept {}
  void fire() { std::exchange(waiter, {}).resume(); }
};
// Logs its number when its frame goes, whether it ended or was destroyed, and fires `then`.
struct leaves {
  std::vector<int>& log;
  int number;
  event* then;
  leaves(std::vector<int>& to, int n, event* next) : log(to), number(n), then(next) {}
  leaves(const leaves&) = delete;
  leaves& operator=(const leaves&) = delete;
  ~leaves() {
    log.push_back(number);
    if (then && then->waiter)
      then->fire();
  }
};
task<void> waits(std::allocator_arg_t, frames_type&, event& on, std::vector<int>& log, int number,
                 event* then = nullptr) {
  const leaves mark(log, number, then);
  co_await on;
}
task<void> holds(std::allocator_arg_t, frames_type& frames, event (&on)[4], std::vector<int>& log,
                 bool ends_one) {
  co_await exec::with_scope([&](exec::open_scope& scope) {
    for (int i = 0; i < 3; ++i)
      scope.start(
          std::allocator_arg, frames,
          waits(std::allocator_arg, frames, on[i], log, i, ends_one && i == 2 ? &on[0] : nullptr));
    return waits(std::allocator_arg, frames, on[3], log, 3);
  });
  log.push_back(99);
}
} // namespace

TEST_CASE("destroying a coroutine that waits for a scope destroys the tasks that still run, the "
          "last one first") {
  frames_type frames;
  event on[4];
  std::vector<int> log;
  const auto waiting = make_detached(holds(std::allocator_arg, frames, on, log, false));
  waiting.resume();
  on[1].fire(); // in the middle of the list
  waiting.destroy();
  CHECK_EQ(log, (std::vector<int>{1, 3, 2, 0}));
  CHECK_EQ(frames.in_use(), 0u);
}

TEST_CASE("a task that ends while its scope is destroyed leaves it, and resumes nobody") {
  frames_type frames;
  event on[4];
  std::vector<int> log;
  const auto waiting = make_detached(holds(std::allocator_arg, frames, on, log, true));
  waiting.resume();
  waiting.destroy(); // 2, as it goes, lets 0 end
  CHECK_EQ(log, (std::vector<int>{3, 2, 0, 1}));
  CHECK_EQ(frames.in_use(), 0u);
}

namespace {
// The number of coroutines from the one that awaits it outward (throw-trace's chain).
struct chain_length {
  std::size_t frames = 0;
  bool await_ready() const noexcept { return false; }
  template <class P>
  bool await_suspend(std::coroutine_handle<P> h) noexcept {
    bool more = false;
    frames = walk_awaiters(h.promise(), 16, [](std::uintptr_t) {}, more);
    return false;
  }
  std::size_t await_resume() const noexcept { return frames; }
};
task<void> counts(std::size_t& out) { out = co_await chain_length{}; }
} // namespace

TEST_CASE("a walk from a task in a scope goes on to the coroutine that waits for the scope") {
  std::size_t from_task = 0;
  start_detached([](std::size_t& out) -> task<void> {
    co_await exec::with_scope([&](exec::open_scope& scope) { scope.start(counts(out)); });
  }(from_task));
  std::size_t from_child = 0;
  start_detached([](std::size_t& out) -> task<void> { co_await counts(out); }(from_child));
  CHECK_EQ(from_task, from_child + 1); // the frame around the task lies between
}
