// What a refused coroutine frame does to run, spawn, scopes, joins and races: each frame that a
// small program takes is refused in turn, and each time the program ends, with every child that
// was started also ended. A program that waited instead would panic in sim::world::stalled.
#include <array>
#include <cstddef>
#include <optional>
#include <utility>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace buckets = vtr::alloc::buckets;

namespace {

struct env {
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
};

// The default pool with a counted number of blocks of each size: `plenty`, or fewer of one.
class rationed_pool {
public:
  static constexpr std::size_t plenty = 12;
  static constexpr std::size_t sizes = buckets::index(2048) + 1; // no frame here is larger
  rationed_pool() {
    take();
    rest_.emplace();
  }
  rationed_pool(const rationed_pool&) = delete;
  rationed_pool& operator=(const rationed_pool&) = delete;
  ~rationed_pool() {
    give(0, plenty);
    rest_.reset();
  }

  // Lends `count` blocks of bucket `scarce`, and plenty of every other.
  void give(std::size_t scarce, std::size_t count) {
    for (std::size_t b = 0; b < held_.size(); ++b)
      for (std::size_t i = 0; i < (b == scarce ? count : plenty); ++i)
        alloc::default_pool::deallocate(std::exchange(held_[b][i], nullptr), buckets::size(b),
                                        buckets::block_align(b));
  }
  // Takes every block back. False if one is missing: a frame was leaked.
  bool take() {
    bool all = true;
    for (std::size_t b = 0; b < held_.size(); ++b)
      for (void*& block : held_[b])
        if (block == nullptr) {
          // With its own alignment: a size alone may go to the next larger bucket.
          block = alloc::default_pool::allocate(buckets::size(b), buckets::block_align(b));
          all &= block != nullptr;
        }
    return all;
  }

private:
  // By bucket; null while lent. Less than a chunk in all: a chunk that is lent whole would be
  // free for blocks of any size.
  std::array<std::array<void*, plenty>, sizes> held_{};
  std::optional<refused_frames::emptied_pool> rest_;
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

// Runs `p` once for each block that it may be refused: the first of a size, the second, and so
// on. How many of the runs met a refusal.
int refused_in_turn(program p) {
  rationed_pool pool;
  int refusals = 0;
  for (std::size_t scarce = 0; scarce < rationed_pool::sizes; ++scarce) {
    for (std::size_t lent = 0; lent < rationed_pool::plenty; ++lent) {
      env e;
      counts c;
      pool.give(scarce, lent);
      try {
        exec::run(e.ex, caught(p, e.ex, c), e.world);
      } catch (const out_of_space& refused) {
        CHECK(refused.code() == errc::no_space);
        ++c.refused;
      }
      exec::drain(e.ex, e.world);
      CHECK_EQ(c.started, c.ended);
      CHECK_EQ(e.ex.stats().live_tasks, 0u);
      CHECK(pool.take());
      CHECK(e.world.now() < time::instant{time::seconds(1).ns}); // nothing slept out its hour
      refusals += c.refused != 0;
    }
  }
  return refusals;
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
    const refused_frames::emptied_pool none;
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

// The numbers are the frames that each program takes, main's two and its starter's included:
// fewer where the compiler puts awaited children in their parent's frame.
TEST_CASE("executor: a when_all ends whichever of its frames is refused") {
  CHECK(refused_in_turn(&joins) >= (testing::elides_awaited_frames ? 6 : 9));
}
TEST_CASE("executor: a when_all with a cancel source ends whichever of its frames is refused") {
  CHECK(refused_in_turn(&joins_with_source) >= (testing::elides_awaited_frames ? 5 : 10));
}
TEST_CASE("executor: a when_any ends whichever of its frames is refused") {
  CHECK(refused_in_turn(&races) >= (testing::elides_awaited_frames ? 5 : 10));
}
TEST_CASE("executor: a scope ends whichever of its frames is refused") {
  CHECK(refused_in_turn(&scopes) >= 7);
}
TEST_CASE("executor: run and drain end whichever frame of a spawned task is refused") {
  CHECK(refused_in_turn(&spawns) >= 7);
}
