// semaphore::take and mutex::lock with a stop: what is taken goes back by itself, however the
// task ends; and what channel::try_send leaves with its caller (sync.hpp). The older forms
// are in sync_test.cpp.
#include <coroutine>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/start.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using time::milliseconds;

namespace {
struct fixture {
  sim::world world;
  exec::executor ex{time::clock_ref(world)};
  std::vector<int> log;
  void turn_of_the_loop() { (void)ex.run_ready(64); }
};

// Takes a place, notes `id` (or -id for a no), waits for `leave` and goes.
task<void> visit(fixture& f, sync::semaphore& places, int id, sync::event& leave,
                 io::cancel_token stop = {}) {
  const auto place = co_await places.take(stop);
  f.log.push_back(place ? id : -id);
  if (place)
    co_await leave.wait();
}
} // namespace

TEST_CASE("sync take: a turn goes back when the task ends, to the one who waited longest") {
  fixture f;
  sync::semaphore places(f.ex, 1);
  sync::event leave(f.ex);
  for (const int id : {1, 2, 3})
    start(visit(f, places, id, leave));
  CHECK_EQ(places.available(), 0u);
  CHECK(f.log == std::vector<int>{1});
  leave.set();
  f.turn_of_the_loop();
  CHECK((f.log == std::vector<int>{1, 2, 3}));
  CHECK_EQ(places.available(), 1u);
}

namespace {
task<void> throws_in(sync::semaphore& places) {
  const auto place = co_await places.take();
  throw std::runtime_error("a fall");
}
} // namespace
TEST_CASE("sync take: an exception gives the turn back too") {
  fixture f;
  sync::semaphore places(f.ex, 1);
  int heard = 0;
  start(throws_in(places), [&](const std::exception&) { ++heard; });
  CHECK_EQ(heard, 1);
  CHECK_EQ(places.available(), 1u);
}

TEST_CASE("sync take: a stop gives a turn that is false and takes nothing") {
  fixture f;
  sync::semaphore places(f.ex, 1);
  sync::event leave(f.ex);
  io::cancel_source stop;
  start(visit(f, places, 1, leave));
  start(visit(f, places, 2, leave, stop.token()));
  stop.request_cancel();
  f.turn_of_the_loop();
  CHECK((f.log == std::vector<int>{1, -2}));
  start(visit(f, places, 3, leave, stop.token())); // stopped before it came
  CHECK((f.log == std::vector<int>{1, -2, -3}));
  leave.set();
  f.turn_of_the_loop();
  CHECK_EQ(places.available(), 1u);
}

TEST_CASE("sync take: a turn moves, ends early, and is ended by one put over it") {
  fixture f;
  sync::semaphore places(f.ex, 0);
  sync::semaphore::turn none;
  CHECK(!none);
  sync::semaphore::turn one(&places); // for a unit that is held
  sync::semaphore::turn moved(std::move(one));
  CHECK(moved);
  CHECK_EQ(places.available(), 0u);
  moved = sync::semaphore::turn(&places);
  CHECK_EQ(places.available(), 1u);
  moved.end();
  moved.end(); // once only
  CHECK(!moved);
  CHECK_EQ(places.available(), 2u);
}

TEST_CASE("sync take: a turn handed to a task that is destroyed before it runs goes on") {
  fixture f;
  sync::semaphore places(f.ex, 0);
  sync::event leave(f.ex);
  auto gone = make_detached(visit(f, places, 1, leave));
  gone.resume();
  start(visit(f, places, 2, leave));
  places.release();
  gone.destroy();
  f.turn_of_the_loop();
  CHECK(f.log == std::vector<int>{2});
  leave.set();
  f.turn_of_the_loop();
  CHECK_EQ(places.available(), 1u);
}

TEST_CASE("sync take: a semaphore destroyed after it handed a turn out leaves it false") {
  fixture f;
  std::optional<sync::semaphore> places(std::in_place, f.ex, 0u);
  sync::event leave(f.ex);
  start(visit(f, *places, 1, leave));
  places->release();
  places.reset();
  f.turn_of_the_loop();
  CHECK(f.log == std::vector<int>{-1});
}

namespace {
task<bool> locks(fixture& f, sync::mutex& door, io::cancel_token stop) {
  const auto mine = co_await door.lock(stop);
  if (!mine)
    co_return false;
  co_await f.ex.sleep_for(milliseconds(1));
  co_return true;
}
} // namespace
TEST_CASE("sync lock: a limit stops a wait for a mutex, whose holder keeps it") {
  fixture f;
  sync::mutex door(f.ex);
  exec::run(
      f.ex,
      [](fixture& all, sync::mutex& m) -> task<void> {
        auto mine = co_await m.lock();
        CHECK(static_cast<bool>(mine));
        const auto entered = [&](auto stop) { return locks(all, m, stop); };
        const bool while_held = co_await io::within(all.ex, milliseconds(5), entered);
        CHECK(!while_held);
        CHECK(m.locked());
        mine.unlock();
        const bool once_free = co_await io::within(all.ex, milliseconds(5), entered);
        CHECK(once_free);

        // The limit around the lock alone, and around a turn: what is taken outlives it.
        const auto lock = [&](auto stop) { return m.lock(stop); };
        const auto held = co_await io::within(all.ex, milliseconds(5), lock);
        CHECK(static_cast<bool>(held));
        co_await all.ex.sleep_for(milliseconds(10));
        CHECK(m.locked());
        const auto late = co_await io::within(all.ex, milliseconds(5), lock);
        CHECK(!late);
        sync::semaphore none(all.ex, 0);
        const auto take = [&](auto stop) { return none.take(stop); };
        const auto turn = co_await io::within(all.ex, milliseconds(5), take);
        CHECK(!turn);
      }(f, door),
      f.world);
  CHECK(!door.locked());
}

TEST_CASE("sync try_send: says whether the value was sent, and leaves it when it was not") {
  using parcel = std::unique_ptr<int>;
  fixture f;
  sync::channel<parcel, 1> belt(f.ex);
  auto first = std::make_unique<int>(1), second = std::make_unique<int>(2);
  CHECK(belt.try_send(first) == sync::send_outcome::sent);
  CHECK(first == nullptr);
  CHECK(belt.try_send(second) == sync::send_outcome::full);
  REQUIRE(second != nullptr);
  CHECK(belt.try_send(std::move(second)) == sync::send_outcome::full);
  REQUIRE(second != nullptr); // NOLINT(bugprone-use-after-move): that is the promise
  belt.close();
  CHECK(belt.try_send(second) == sync::send_outcome::closed); // though it is full as well
  CHECK(belt.try_receive() != std::nullopt);
  CHECK(belt.try_send(second) == sync::send_outcome::closed);
  REQUIRE(second != nullptr);
  CHECK_EQ(*second, 2);
}
