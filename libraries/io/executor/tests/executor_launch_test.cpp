// exec::run(launch): a whole program, and what becomes of it in each way that it can end
// (launch.hpp, this_machine.hpp).
#include <coroutine>
#include <stdexcept>
#include <string>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/this_machine.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using time::milliseconds;

namespace {

task<void> later(exec::executor& ex, int& ended) {
  co_await ex.sleep_for(milliseconds(5));
  ++ended;
}
task<int> answer(exec::executor& ex) {
  co_await ex.sleep_for(milliseconds(1));
  co_return 42;
}
task<int> throws(exec::executor& ex) {
  co_await ex.sleep_for(milliseconds(1));
  throw std::runtime_error("no fuel");
}
task<void> loops(exec::executor& ex, io::cancel_token stop = {}) {
  while (co_await ex.sleep_for(milliseconds(1), stop)) {
  }
}
struct never {
  bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<>) noexcept {}
  void await_resume() noexcept {}
};
task<void> stuck(exec::executor&) { co_await never{}; }
} // namespace

TEST_CASE("run gives what the program returned") { CHECK_EQ(exec::run(answer), 42); }

TEST_CASE("run waits for what was spawned and left") {
  sim::world world;
  int ended = 0;
  const int got = exec::run(world, [&](exec::executor& ex) {
    ex.spawn(later(ex, ended));
    return answer(ex);
  });
  CHECK_EQ(got, 42);
  CHECK_EQ(ended, 1);
  exec::run(world, [&](exec::executor& ex) { ex.spawn(later(ex, ended)); }); // and no task
  CHECK_EQ(ended, 2);
  // A task that the executor does not count: its timer tells.
  exec::run(world, [&](exec::executor& ex) { start_detached(later(ex, ended)); });
  CHECK_EQ(ended, 3);
}

namespace {
struct bell_rope {
  std::coroutine_handle<> waiter;
  bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiter = h; }
  void await_resume() noexcept {}
};
task<void> hears(bell_rope& rope, int& ended) {
  co_await rope;
  ++ended;
}
task<void> steps_aside(exec::executor& ex, int& ended) {
  co_await ex.yield();
  ++ended;
}
} // namespace

TEST_CASE("run waits for a task that the machine wakes, and for one that only stepped aside") {
  sim::world world;
  int ended = 0;
  bell_rope rope;
  world.after(milliseconds(3), [&] { rope.waiter.resume(); });
  exec::run(world, [&](exec::executor& ex) { ex.spawn(hears(rope, ended)); }); // no timer
  CHECK_EQ(ended, 1);
  exec::run(world, [&](exec::executor& ex) { start_detached(steps_aside(ex, ended)); });
  CHECK_EQ(ended, 2);
}

namespace {
template <class Launch>
std::string thrown_from(Launch launch) {
  sim::world world;
  try {
    (void)exec::run(world, launch);
  } catch (const std::runtime_error& e) {
    return e.what();
  } catch (int) {
    return "an int";
  }
  return "nothing";
}
} // namespace

TEST_CASE("run throws what the program threw when nothing else runs") {
  CHECK_EQ(thrown_from(throws), std::string("no fuel"));
  CHECK_EQ(thrown_from([](exec::executor& ex) -> task<int> {
             if (!ex.has_ready())
               throw std::runtime_error("no map");
             return answer(ex);
           }),
           std::string("no map"));
  // A service in a scope ends with the program, so nothing is left.
  CHECK_EQ(thrown_from([](exec::executor& ex) -> task<int> {
             co_return co_await exec::with_scope([&](exec::open_scope& scope) {
               scope.start(loops(ex, scope.token()));
               return throws(ex);
             });
           }),
           std::string("no fuel"));
}

TEST_CASE("run ends the program when it threw while a spawned task runs, with its text") {
  for (const bool early : {false, true}) {
    const auto [died, text] = testing::panics_with([early] {
      sim::world world;
      (void)exec::run(world, [early](exec::executor& ex) {
        ex.spawn(loops(ex));
        for (int i = 0; i < 11; ++i)
          ex.spawn(loops(ex));
        if (early)
          throw std::runtime_error("no fuel");
        return throws(ex);
      });
    });
    CHECK(died);
    CHECK(text.find("\"no fuel\", and 12 spawned task(s) still run that nobody can stop: start "
                    "them in exec::with_scope") != std::string::npos);
  }
}

TEST_CASE("run cuts a long text short, not the advice, and names what is no std::exception") {
  auto [died, text] = testing::panics_with([] {
    sim::world world;
    exec::run(world, [](exec::executor& ex) {
      ex.spawn(loops(ex));
      throw std::runtime_error(std::string(300, 'x'));
    });
  });
  CHECK(died);
  CHECK(text.find(std::string(80, 'x') + "\", and 1 spawned") != std::string::npos);
  CHECK(text.find("in exec::with_scope") != std::string::npos);
  std::tie(died, text) = testing::panics_with([] {
    sim::world world;
    exec::run(world, [](exec::executor& ex) {
      ex.spawn(loops(ex));
      throw 7;
    });
  });
  CHECK(died);
  CHECK(text.find("something that is no std::exception") != std::string::npos);
}

TEST_CASE("run says when every task waits for what cannot come") {
  const auto [died, text] = testing::panics_with([] { exec::run(stuck); });
  CHECK(died);
  CHECK(text.find("every task waits for something that cannot come") != std::string::npos);
}

namespace {
// As a ring is: it can wait, and has no clock.
struct bell {
  int waits = 0;
  bool poll() noexcept { return false; }
  void wait(time::instant deadline) noexcept {
    ++waits;
    time::system_clock::sleep_until(deadline);
  }
};
task<int> looks_at(exec::executor& ex, bell& on) {
  co_await ex.sleep_for(milliseconds(2));
  co_return on.waits;
}
} // namespace

TEST_CASE("run hands the machine to a launch that takes it, and lends it a clock") {
  bell on;
  const time::instant before = time::system_clock().now();
  CHECK(exec::run(on, looks_at) >= 1);
  CHECK(time::system_clock().now() - before >= milliseconds(2));
}

TEST_CASE("an executor takes a clock, or a machine that has one, as it is") {
  sim::world world;
  exec::executor ex(world);
  CHECK(ex.now() == world.now());
  static_assert(!std::is_constructible_v<exec::executor, exec::executor&>);
  static_assert(!std::is_constructible_v<exec::executor, const exec::executor&>);
}
