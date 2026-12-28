// exec::quiet_timer: no program waits for one, it fires while the loop runs, and what becomes
// of one that is still armed when a run has ended.
#include <memory>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/quiet_timer.hpp>
#include <vtr/exec/this_machine.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using time::milliseconds;
using time::seconds;

namespace {

struct env {
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
};

// What a library keeps, and gives back when its timer says so.
struct pantry {
  explicit pantry(exec::executor& ex) noexcept
      : tidy(ex, this, [](void* own) noexcept { static_cast<pantry*>(own)->throw_out(); }) {}
  void throw_out() noexcept {
    ++thrown_out;
    if (again.ns != 0)
      tidy.arm(tidy.when + again);
  }
  int thrown_out = 0;
  time::duration again{}; // due again after that, if not zero
  exec::quiet_timer tidy;
};

task<void> sleeps(exec::executor& ex, time::duration how_long) { co_await ex.sleep_for(how_long); }

// A program with a pantry of its own that somebody spawned still uses when it has ended.
task<void> uses_a_pantry(exec::executor& ex, time::duration how_long) {
  pantry own(ex);
  own.tidy.arm(ex.now() + seconds(50));
  co_await ex.sleep_for(how_long);
}

} // namespace

TEST_CASE("quiet timer: armed_timers leaves it out, however it is armed and ends") {
  env e;
  pantry one(e.ex);
  auto other = std::make_unique<pantry>(e.ex);
  const auto counts = [&](std::size_t awaited) { return e.ex.armed_timers() == awaited; };
  io::cancel_source late;
  const exec::executor::deadline somebodys(e.ex, late, e.ex.now() + seconds(9));
  CHECK(counts(1));
  one.tidy.arm(e.ex.now() + milliseconds(5));
  other->tidy.arm(e.ex.now() + milliseconds(3));
  CHECK(one.tidy.armed() && other->tidy.armed());
  CHECK(counts(1));
  one.tidy.arm(e.ex.now() + milliseconds(2)); // another time
  CHECK(counts(1));
  one.tidy.disarm();
  one.tidy.disarm();
  CHECK(!one.tidy.armed());
  CHECK(counts(1));
  one.tidy.arm(e.ex.now() + milliseconds(2));
  other.reset(); // disarmed with its owner
  CHECK(counts(1));
  exec::run(e.ex, sleeps(e.ex, milliseconds(4)), e.world); // and it fires
  CHECK_EQ(one.thrown_out, 1);
  CHECK(!one.tidy.armed());
  CHECK(counts(1));
}

TEST_CASE("quiet timer: it fires while the loop runs, and may be armed again from there") {
  env e;
  pantry one(e.ex);
  one.again = milliseconds(10);
  one.tidy.arm(e.ex.now() + seconds(60)); // another time takes its place
  one.tidy.arm(e.ex.now() + milliseconds(10));
  exec::run(e.ex, sleeps(e.ex, milliseconds(35)), e.world);
  CHECK_EQ(one.thrown_out, 3);
  CHECK_EQ(e.ex.armed_timers(), std::size_t{0});
}

TEST_CASE("quiet timer: one that is due after the run fires in the next, if its owner is there") {
  env e;
  pantry stays(e.ex);
  int later = 0;
  auto goes = std::make_unique<exec::quiet_timer>(
      e.ex, &later, [](void* count) noexcept { ++*static_cast<int*>(count); });
  stays.tidy.arm(e.ex.now() + milliseconds(20));
  goes->arm(e.ex.now() + milliseconds(20));
  exec::run(e.ex, sleeps(e.ex, milliseconds(5)), e.world);
  CHECK(stays.tidy.armed() && goes->armed());
  goes.reset(); // between two runs
  CHECK_EQ(stays.thrown_out, 0);
  exec::run(e.ex, sleeps(e.ex, milliseconds(30)), e.world);
  CHECK_EQ(stays.thrown_out, 1);
  CHECK_EQ(later, 0);
}

TEST_CASE("quiet timer: an executor that goes while one is armed panics") {
  const auto [died, said] = testing::panics_with([] {
    auto e = std::make_unique<env>();
    pantry one(e->ex);
    one.tidy.arm(e->ex.now() + seconds(1));
    e.reset();
    testing::exit_child(0);
  });
  CHECK(died);
  CHECK(said.contains("timers_.empty()"));
}

TEST_CASE("quiet timer: a whole program ends beside one, on a made-up machine and on this one") {
  sim::world world;
  const auto start = world.now();
  exec::run(world, [](exec::executor& ex) { return uses_a_pantry(ex, milliseconds(5)); });
  CHECK((world.now() - start) == milliseconds(5));
  // One that somebody spawned has is waited for as he is, and no longer.
  exec::run(world, [](exec::executor& ex) {
    ex.spawn(uses_a_pantry(ex, milliseconds(20)));
    return sleeps(ex, milliseconds(1));
  });
  CHECK((world.now() - start) == milliseconds(25));

  const time::system_clock clock;
  const auto before = clock.now();
  exec::run([](exec::executor& ex) { return uses_a_pantry(ex, milliseconds(5)); });
  CHECK(clock.now() - before < seconds(20));
}

TEST_CASE("quiet timer: ten thousand sleepers cost it nothing, nor it them") {
  env e;
  pantry one(e.ex);
  one.tidy.arm(e.ex.now() + milliseconds(1));
  for (int i = 0; i < 10'000; ++i)
    e.ex.spawn(sleeps(e.ex, milliseconds(2)));
  CHECK_EQ(e.ex.armed_timers(), std::size_t{10'000});
  exec::run(e.ex, sleeps(e.ex, milliseconds(3)), e.world);
  CHECK_EQ(one.thrown_out, 1);
  CHECK_EQ(e.ex.armed_timers(), std::size_t{0});
  CHECK_EQ(e.ex.stats().live_tasks, std::size_t{0});
}
