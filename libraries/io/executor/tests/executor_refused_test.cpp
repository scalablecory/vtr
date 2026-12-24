// What a refused coroutine frame does to run, spawn, scopes, joins and races: each frame that a
// small program takes is refused in turn, and each time the program ends, with every child that
// was started also ended. A program that waited instead would panic in sim::world::stalled.
#include <cstddef>
#include <utility>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using refused_frames::refuse_nth;

namespace {

struct env {
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
};

struct counts {
  int started = 0, ended = 0; // children's bodies
  int refused = 0;            // out_of_space caught, or a spawn that said no
};

struct in_child {
  counts& all;
  explicit in_child(counts& c) noexcept : all(c) { ++all.started; }
  in_child(const in_child&) = delete;
  in_child& operator=(const in_child&) = delete;
  ~in_child() { ++all.ended; }
};
task<void> child(exec::executor& ex, counts& c, int ms, io::cancel_token stop = {}) {
  const in_child counted(c);
  (void)co_await ex.sleep_for(time::milliseconds(ms), stop);
}

task<void> joins(exec::executor& ex, counts& c) {
  co_await vtr::when_all(child(ex, c, 1), child(ex, c, 2), child(ex, c, 3));
}
task<void> joins_with_source(exec::executor& ex, counts& c) {
  io::cancel_source over;
  co_await exec::when_all(over, child(ex, c, 1, over.token()), child(ex, c, 2, over.token()));
}
task<void> races(exec::executor& ex, counts& c) {
  io::cancel_source over;
  (void)co_await exec::when_any(over, child(ex, c, 1, over.token()),
                                child(ex, c, 3600'000, over.token()));
}
task<void> scopes(exec::executor& ex, counts& c) {
  exec::task_scope scope(ex);
  try {
    for (int i = 0; i < 3; ++i)
      if (!scope.spawn(child(ex, c, 3600'000 * i, scope.token())))
        ++c.refused;
  } catch (const out_of_space&) {
    ++c.refused;
  }
  scope.cancel();
  co_await scope.join();
}
task<void> spawns(exec::executor& ex, counts& c) {
  for (int i = 0; i < 3; ++i)
    if (!ex.spawn(child(ex, c, i)))
      ++c.refused;
  co_return;
}

using program = task<void> (*)(exec::executor&, counts&);
// As a program's main task has to: what leaves run's task is a panic.
task<void> caught(program p, exec::executor& ex, counts& c) {
  try {
    co_await p(ex, c);
  } catch (const out_of_space&) {
    ++c.refused;
  }
}

// Runs `p` once for each frame that it takes, with that frame refused, and `count` - 1 after
// it. How many frames that were.
std::size_t refused_in_turn(program p, std::size_t count) {
  for (std::size_t n = 1;; ++n) {
    REQUIRE(n < 100); // a program that takes ever more frames
    env e;
    counts c;
    const refuse_nth refusal(n, count);
    try {
      exec::run(e.ex, caught(p, e.ex, c), e.world);
    } catch (const out_of_space& refused) {
      CHECK(refused.code() == errc::no_space);
      ++c.refused;
    }
    exec::drain(e.ex, e.world);
    CHECK_EQ(c.started, c.ended);
    CHECK_EQ(e.ex.stats().live_tasks, 0u);
    CHECK(e.world.now() < time::instant{time::seconds(1).ns}); // nothing slept out its hour
    CHECK_EQ(c.refused != 0, refusal.refused() != 0);          // the program was told
    if (refusal.refused() == 0)
      return n - 1;
  }
}
// The same with that one frame refused, and with every frame from it on.
void check_each_refused(program p, std::size_t frames) {
  CHECK(refused_in_turn(p, 1) >= frames);
  CHECK(refused_in_turn(p, refuse_nth::every_later) >= frames);
}

} // namespace

TEST_CASE("executor: run without memory for its starter throws out_of_space, and the task never "
          "starts") {
  env e;
  counts c;
  void (*volatile run)(exec::executor&, task<void>, sim::world&) = &exec::run<sim::world>;
  bool thrown = false;
  auto t = child(e.ex, c, 1);
  {
    const refuse_nth starter(1);
    try {
      run(e.ex, std::move(t), e.world);
    } catch (const out_of_space& refused) {
      thrown = refused.code() == errc::no_space;
    }
  }
  CHECK(thrown);
  CHECK_EQ(c.started, 0);
  CHECK_EQ(e.ex.stats().loop_iterations, 0u);
  run(e.ex, child(e.ex, c, 1), e.world); // the executor is as it was
  CHECK_EQ(c.ended, 1);
}

// The numbers are the frames that each program takes at least, main's two and its starter's
// included: fewer where the compiler puts awaited children in their parent's frame.
TEST_CASE("executor: a when_all ends whichever of its frames is refused") {
  check_each_refused(&joins, testing::elides_awaited_frames ? 6 : 9);
}
TEST_CASE("executor: a when_all with a cancel source ends whichever of its frames is refused") {
  check_each_refused(&joins_with_source, testing::elides_awaited_frames ? 5 : 10);
}
TEST_CASE("executor: a when_any ends whichever of its frames is refused") {
  check_each_refused(&races, testing::elides_awaited_frames ? 6 : 10);
}
TEST_CASE("executor: a scope ends whichever of its frames is refused") {
  check_each_refused(&scopes, 9);
}
TEST_CASE("executor: run and drain end whichever frame of a spawned task is refused") {
  check_each_refused(&spawns, 9);
}
