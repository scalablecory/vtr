// throw-trace's awaited part: the coroutines an exception left, walked from the innermost
// one's async frame (vtr/coro/async_frame.hpp) when it first crossed a coroutine boundary, or,
// with the full tier (VTR_ASYNC_FRAMES), from the running one at the throw, each awaiting one
// named by where it waits.
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/trace.hpp>
#include <vtr/time/time.hpp>

namespace trace = vtr::throw_trace;

namespace {

// Writes the function naming the awaiting coroutine's frame (what the walk reads there)
// to `out`, and, with the full tier, where the coroutine awaiting it waits (its header's site,
// what the walk gives for that one) to `out_site`, without suspending it.
struct own_frame {
  std::uintptr_t* out;
  std::uintptr_t* out_site = nullptr;
  bool await_ready() noexcept { return false; }
  bool await_suspend(std::coroutine_handle<> self) noexcept {
    *out = vtr::frame_function(self.address());
#if VTR_ASYNC_FRAMES
    if (out_site != nullptr)
      *out_site =
          std::coroutine_handle<vtr::async_frame>::from_address(self.address()).promise().site;
#endif
    return false;
  }
  void await_resume() noexcept {}
};

// What a test's coroutines saw: each one's frame function, and the record its catch found.
// With the full tier, `site[n]` is where level n - 1 waits for level n.
struct seen {
  std::uintptr_t level[4]{};
  std::uintptr_t site[4]{};
  trace::record found{};
  bool caught = false;
};

// What the walk records for level `n` of a chain whose level n + 1 it came from: the place it
// waits in with the full tier (an address inside its call), else its frame's function.
std::uintptr_t awaiting(const seen& s, int n) {
#if VTR_ASYNC_FRAMES
  return s.site[n + 1] - 1;
#else
  return s.level[n];
#endif
}

vtr::task<void> level3(seen* s) {
  co_await own_frame{&s->level[3], &s->site[3]};
  throw std::runtime_error("three awaits deep");
}
vtr::task<void> level2(seen* s) {
  co_await own_frame{&s->level[2], &s->site[2]};
  co_await level3(s);
}
vtr::task<void> level1(seen* s) {
  co_await own_frame{&s->level[1], &s->site[1]};
  co_await level2(s);
}
vtr::task<void> catches_three_deep(seen* s) {
  co_await own_frame{&s->level[0]};
  try {
    co_await level1(s);
  } catch (const std::runtime_error& e) {
    if (const auto r = trace::find(e))
      s->found = *r;
    s->caught = true;
  }
}

vtr::task<void> passes(std::uintptr_t* out) { co_await own_frame{out}; }
vtr::task<void> fails_in_child(seen* s) {
  co_await own_frame{&s->level[1]};
  throw std::runtime_error("in a when_all child");
}
vtr::task<void> catches_from_when_all(seen* s) {
  co_await own_frame{&s->level[0]};
  std::uintptr_t sibling = 0;
  try {
    co_await vtr::when_all(passes(&sibling), fails_in_child(s));
  } catch (const std::runtime_error& e) {
    if (const auto r = trace::find(e))
      s->found = *r;
    s->caught = true;
  }
}

// A clock that never moves: the scope's children run to their throw without a timer.
struct still_clock {
  [[nodiscard]] vtr::time::instant now() const noexcept { return {}; }
};

vtr::task<void> scope_grandchild(seen* s) {
  co_await own_frame{&s->level[2], &s->site[2]};
  throw std::runtime_error("under a task_scope child");
}
vtr::task<void> scope_child(seen* s) {
  co_await own_frame{&s->level[1]};
  co_await scope_grandchild(s);
}
vtr::task<void> catches_from_scope(vtr::exec::executor& ex, seen* s) {
  co_await own_frame{&s->level[0]};
  vtr::exec::task_scope scope(ex);
  scope.spawn(scope_child(s));
  try {
    co_await scope.join();
  } catch (const std::runtime_error& e) {
    if (const auto r = trace::find(e))
      s->found = *r;
    s->caught = true;
  }
}

vtr::task<void> catches_where_thrown(seen* s) {
  co_await own_frame{&s->level[0]};
  try {
    throw std::runtime_error("caught in its coroutine");
  } catch (const std::runtime_error& e) {
    if (const auto r = trace::find(e))
      s->found = *r;
    s->caught = true;
  }
  co_return;
}

#if VTR_ASYNC_FRAMES
void (*volatile throw_here)(const char*) = [](const char* what) { throw std::runtime_error(what); };
void keep(const std::runtime_error& e, trace::record& out) {
  if (const auto r = trace::find(e))
    out = *r;
}

std::coroutine_handle<> parked; // the task that `park` left, for `wakes` to resume
struct park {
  bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<> task) noexcept { parked = task; }
  void await_resume() noexcept {}
};
// Resumed by `wakes` inside its own run, as an event's set can: it throws and catches there.
vtr::task<void> woken(seen* s) {
  co_await park{};
  co_await own_frame{&s->level[1]};
  try {
    throw_here("in the woken task");
  } catch (const std::runtime_error& e) {
    keep(e, s->found);
    s->caught = true;
  }
}
// Resumes the parked task, which runs to its end in that call, then throws and catches.
vtr::task<void> wakes(seen* s, trace::record* out_after) {
  co_await own_frame{&s->level[0]};
  std::exchange(parked, nullptr).resume();
  try {
    throw_here("in the task that woke it");
  } catch (const std::runtime_error& e) {
    keep(e, *out_after);
  }
}

// Awaits a task that parks: when that one, resumed from outside every task, ends, this one
// goes on and throws.
vtr::task<void> parks() { co_await park{}; }
// Parks, then, resumed by `wakes` inside its run, awaits a task that parks again.
vtr::task<void> woken_awaits() {
  co_await park{};
  co_await parks();
}
vtr::task<void> goes_on(seen* s) {
  co_await std::suspend_never{}; // an await that does not suspend
  co_await own_frame{&s->level[0]};
  co_await parks();
  try {
    throw_here("after a task that parked");
  } catch (const std::runtime_error& e) {
    keep(e, s->found);
    s->caught = true;
  }
}

using vtr::testing::counting_frames;
vtr::task<void> elided_leaf(std::allocator_arg_t, counting_frames&, seen* s) {
  co_await own_frame{&s->level[2], &s->site[2]};
  throw_here("in an elided frame");
}
vtr::task<void> elided_middle(std::allocator_arg_t, counting_frames& frames, seen* s) {
  co_await own_frame{&s->level[1], &s->site[1]};
  co_await elided_leaf(std::allocator_arg, frames, s);
}
vtr::task<void> elided_top(std::allocator_arg_t, counting_frames& frames, seen* s) {
  co_await own_frame{&s->level[0]};
  try {
    co_await elided_middle(std::allocator_arg, frames, s);
  } catch (const std::runtime_error& e) {
    keep(e, s->found);
    s->caught = true;
  }
}

// Rethrows, in a task, an exception thrown outside every task.
vtr::task<void> rethrows(seen* s, std::exception_ptr thrown) {
  co_await own_frame{&s->level[1]};
  std::rethrow_exception(std::move(thrown));
}
vtr::task<void> catches_rethrown(seen* s, std::exception_ptr thrown) {
  try {
    co_await rethrows(s, std::move(thrown));
  } catch (const std::runtime_error& e) {
    keep(e, s->found);
    s->caught = true;
  }
}

// An awaiter of no vtr type that parks its coroutine and throws when resumed: the promise
// wraps it (async_entering), so the coroutine is current again at the throw although it is
// resumed from outside every task.
struct throws_when_resumed {
  bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<> task) noexcept { parked = task; }
  void await_resume() { throw_here("from a foreign awaiter"); }
};
// An awaiter of no vtr type whose suspension throws, which resumes the coroutine at once.
struct throws_when_suspending {
  bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<> /*task*/) { throw_here("from a foreign suspend"); }
  void await_resume() noexcept {}
};
template <class Foreign>
vtr::task<void> awaits_foreign(seen* s) {
  co_await own_frame{&s->level[1], &s->site[1]};
  co_await Foreign{};
}
template <class Foreign>
vtr::task<void> catches_foreign(seen* s) {
  co_await own_frame{&s->level[0]};
  try {
    co_await awaits_foreign<Foreign>(s);
  } catch (const std::runtime_error& e) {
    keep(e, s->found);
    s->caught = true;
  }
}

// Catches what a foreign awaiter's suspension throws in the coroutine that awaits it: no
// boundary is crossed, so the record has only the throw's own walk.
vtr::task<void> catches_own_suspend(seen* s) {
  co_await own_frame{&s->level[0]};
  try {
    co_await throws_when_suspending{};
  } catch (const std::runtime_error& e) {
    keep(e, s->found);
    s->caught = true;
  }
}
// Resumes the parked task inside its own run, as an event's set can.
vtr::task<void> resumes_parked(seen* s) {
  co_await own_frame{&s->level[1]};
  std::exchange(parked, nullptr).resume();
}
vtr::task<void> parks_then_catches_own_suspend(seen* s) {
  co_await park{};
  co_await catches_own_suspend(s);
}

// Awaiters of no vtr type whose suspension may throw and does not: they park the coroutine,
// the one returning nothing, the other true.
struct parks_may_throw {
  bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<> task) { parked = task; } // NOLINT: not noexcept
  void await_resume() noexcept {}
};
struct parks_may_throw_bool {
  bool await_ready() noexcept { return false; }
  bool await_suspend(std::coroutine_handle<> task) { // NOLINT: not noexcept
    parked = task;
    return true;
  }
  void await_resume() noexcept {}
};
vtr::task<void> parks_twice() {
  co_await parks_may_throw{};
  co_await parks_may_throw_bool{};
}
// The record of a throw outside every task, now.
trace::record thrown_outside() {
  trace::record found{};
  try {
    throw_here("outside every task");
  } catch (const std::runtime_error& e) {
    keep(e, found);
  }
  return found;
}

// Throws and keeps what it caught, for another task to rethrow.
vtr::task<void> throws_and_keeps(seen* s, std::exception_ptr* out) {
  co_await own_frame{&s->level[2]};
  try {
    throw_here("kept for another task");
  } catch (const std::runtime_error&) {
    *out = std::current_exception();
  }
}

// Waits for a callback that `*out` answers.
vtr::task<void> waits_for_callback(seen* s, vtr::callback_done<void>* out) {
  co_await own_frame{&s->level[1]};
  co_await vtr::callback([out](vtr::callback_done<void> done) { *out = done; });
}
vtr::task<void> catches_from_callback(seen* s, vtr::callback_done<void>* out) {
  co_await own_frame{&s->level[0]};
  try {
    co_await waits_for_callback(s, out);
  } catch (const std::runtime_error& e) {
    keep(e, s->found);
    s->caught = true;
  }
}
#endif

// A chain of `depth` coroutines over a leaf that throws.
vtr::task<void> recurse(int depth) {
  if (depth == 0)
    throw std::runtime_error("at the bottom");
  co_await recurse(depth - 1);
}
vtr::task<void> catches_deep(seen* s, int depth) {
  try {
    co_await recurse(depth);
  } catch (const std::runtime_error& e) {
    if (const auto r = trace::find(e))
      s->found = *r;
    s->caught = true;
  }
}

} // namespace

TEST_CASE("throw-trace: a throw three awaits deep records each awaiting coroutine, the "
          "innermost first") {
  seen s;
  vtr::start_detached(catches_three_deep(&s));
  REQUIRE(s.caught);
  // level3, level2, level1, the catching task and the detached starter that runs it.
  CHECK_EQ(s.found.awaited, 5u);
  CHECK(!s.found.awaited_truncated);
  CHECK_EQ(s.found.awaiters[0], s.level[3]);
  CHECK_EQ(s.found.awaiters[1], awaiting(s, 2));
  CHECK_EQ(s.found.awaiters[2], awaiting(s, 1));
  CHECK_EQ(s.found.awaiters[3], awaiting(s, 0));
  CHECK(s.level[3] != s.level[2] && s.level[2] != s.level[1]);
#if VTR_ASYNC_FRAMES
  // Three places, none of them a frame's function.
  CHECK(s.site[3] != 0 && s.site[3] != s.site[2] && s.site[2] != s.site[1]);
  CHECK(awaiting(s, 2) != s.level[2]);
#endif
  // The machine part is kept too.
  CHECK(s.found.count > 0);
}

TEST_CASE("throw-trace: a chain from a task resumed by its handle ends at that task, which "
          "nothing awaits") {
  seen s;
  auto top = catches_three_deep(&s);
  top.handle().resume(); // the continuation stays the no-op coroutine: no starter
  REQUIRE(top.done());
  REQUIRE(s.caught);
  // level3, level2, level1 and the catching task, which ends the chain.
  CHECK_EQ(s.found.awaited, 4u);
  CHECK(!s.found.awaited_truncated);
  CHECK_EQ(s.found.awaiters[0], s.level[3]);
  CHECK_EQ(s.found.awaiters[3], awaiting(s, 0));
}

TEST_CASE("throw-trace: a throw out of a when_all child records the child, then the "
          "coroutine awaiting the when_all") {
  seen s;
  vtr::start_detached(catches_from_when_all(&s));
  REQUIRE(s.caught);
  // The failing child, when_all's runner of it, the catching task and the starter.
  CHECK_EQ(s.found.awaited, 4u);
  CHECK_EQ(s.found.awaiters[0], s.level[1]);
  CHECK_EQ(s.found.awaiters[2], s.level[0]);
}

TEST_CASE("throw-trace: a throw under a task_scope child records the child's chain up to its "
          "starter, not the coroutine that joins") {
  still_clock clock;
  vtr::exec::executor ex{vtr::time::clock_ref(clock)};
  seen s;
  vtr::start_detached(catches_from_scope(ex, &s));
  REQUIRE(s.caught);
  // The grandchild, the child and the scope's starter of it: a scope's child is detached,
  // so its chain ends there, and join's rethrow keeps the record its boundary wrote.
  CHECK_EQ(s.found.awaited, 3u);
  CHECK(!s.found.awaited_truncated);
  CHECK_EQ(s.found.awaiters[0], s.level[2]);
  CHECK_EQ(s.found.awaiters[1], awaiting(s, 1));
  CHECK(s.found.awaiters[2] != s.level[0]);
  CHECK(s.level[2] != s.level[1]);
  CHECK(s.found.count > 0);
}

#if VTR_ASYNC_FRAMES
TEST_CASE("throw-trace: an exception caught in the coroutine that threw it records that "
          "coroutine and its starter") {
  seen s;
  vtr::start_detached(catches_where_thrown(&s));
  REQUIRE(s.caught);
  CHECK(s.found.count > 0);
  // The throw walks from the running coroutine: it, then the detached starter.
  CHECK_EQ(s.found.awaited, 2u);
  CHECK_EQ(s.found.awaiters[0], s.level[0]);
}

TEST_CASE("throw-trace: a task resumed inside another's run records its own chain, and the "
          "other's after it ends") {
  seen s;
  trace::record after{};
  vtr::start_detached(woken(&s));
  REQUIRE(parked);
  vtr::start_detached(wakes(&s, &after));
  REQUIRE(s.caught);
  // Each: the task that threw, then its detached starter.
  CHECK_EQ(s.found.awaited, 2u);
  CHECK_EQ(s.found.awaiters[0], s.level[1]);
  CHECK_EQ(after.awaited, 2u);
  CHECK_EQ(after.awaiters[0], s.level[0]);
  CHECK(s.level[0] != s.level[1]);
  CHECK(vtr::detail::current_frame() == nullptr);
}

TEST_CASE("throw-trace: a task resumed inside another's run that starts one which parks gives the "
          "core back to the other") {
  seen s;
  trace::record after{};
  vtr::start_detached(woken_awaits());
  REQUIRE(parked);
  vtr::start_detached(wakes(&s, &after)); // resumes it: it starts parks(), which parks
  REQUIRE(parked);
  // The task that woke it threw as the current one: its own chain.
  CHECK_EQ(after.awaited, 2u);
  CHECK_EQ(after.awaiters[0], s.level[0]);
  CHECK(vtr::detail::current_frame() == nullptr);
  std::exchange(parked, nullptr).resume(); // ends parks(), then woken_awaits
  CHECK(vtr::detail::current_frame() == nullptr);
}

TEST_CASE("throw-trace: a task that awaited one which parked is current again when it goes on, "
          "and none is once all have stopped") {
  seen s;
  vtr::start_detached(goes_on(&s));
  REQUIRE(parked);
  CHECK(vtr::detail::current_frame() == nullptr);
  std::exchange(parked, nullptr).resume();
  REQUIRE(s.caught);
  CHECK_EQ(s.found.awaited, 2u);
  CHECK_EQ(s.found.awaiters[0], s.level[0]);
  CHECK(vtr::detail::current_frame() == nullptr);
}

TEST_CASE("throw-trace: a chain whose frames are elided into their callers records each task "
          "at its await") {
  counting_frames frames;
  seen s;
  vtr::start_detached(elided_top(std::allocator_arg, frames, &s));
  REQUIRE(s.caught);
  // An optimizing Clang places the middle and the leaf in the top's frame.
  CHECK_EQ(frames.allocations, vtr::testing::elides_awaited_frames ? 1u : 3u);
  CHECK_EQ(s.found.awaited, 4u);
  CHECK_EQ(s.found.awaiters[0], s.level[2]);
  CHECK_EQ(s.found.awaiters[1], awaiting(s, 1));
  CHECK_EQ(s.found.awaiters[2], awaiting(s, 0));
  CHECK(s.site[2] != 0 && s.site[2] != s.site[1]);
}

TEST_CASE("throw-trace: a throw outside every task, in the place of a record that had tasks, "
          "takes the chain of the task it is first rethrown in") {
  seen before;
  vtr::start_detached(catches_three_deep(&before));
  REQUIRE(before.found.awaited == 5u); // the place that the next record takes had tasks
  std::exception_ptr thrown;
  try {
    throw_here("outside every task");
  } catch (const std::runtime_error& e) {
    const auto r = trace::find(e);
    REQUIRE(r);
    CHECK_EQ(r->awaited, 0u);
    thrown = std::current_exception();
  }
  seen s;
  vtr::start_detached(catches_rethrown(&s, std::move(thrown)));
  REQUIRE(s.caught);
  // The boundary it crosses gives it the chain from there: rethrows, the catching task, the
  // starter.
  CHECK_EQ(s.found.awaited, 3u);
  CHECK_EQ(s.found.awaiters[0], s.level[1]);
}

TEST_CASE("throw-trace: an exception thrown outside every task and given to a waiting callback "
          "takes the chain of the task that waited") {
  seen s;
  vtr::callback_done<void> done{{}};
  vtr::start_detached(catches_from_callback(&s, &done));
  REQUIRE(!s.caught);
  try {
    throw_here("given to a callback");
  } catch (const std::runtime_error&) {
    done.fail(std::current_exception()); // the waiting task goes on, and fails, in here
  }
  REQUIRE(s.caught);
  CHECK(s.found.count > 0);
  // The waiting task, the catching one and the starter: from the boundary the rethrow
  // crosses, as the throw had no task to walk from.
  CHECK_EQ(s.found.awaited, 3u);
  CHECK_EQ(s.found.awaiters[0], s.level[1]);
}

TEST_CASE("throw-trace: an exception caught in one task and rethrown in another keeps the "
          "chain of the task that threw it") {
  std::exception_ptr kept;
  seen first;
  vtr::start_detached(throws_and_keeps(&first, &kept));
  REQUIRE(kept);
  seen s;
  vtr::start_detached(catches_rethrown(&s, kept));
  REQUIRE(s.caught);
  // The thrower and its starter, from the throw's own walk; the rethrowing task's boundary
  // leaves the record as it is.
  CHECK_EQ(s.found.awaited, 2u);
  CHECK_EQ(s.found.awaiters[0], first.level[2]);
  CHECK(first.level[2] != s.level[1]);
}

TEST_CASE("throw-trace: a throw from a foreign awaiter's resume, its task resumed from outside "
          "every task, records the task and those that await it") {
  seen s;
  vtr::start_detached(catches_foreign<throws_when_resumed>(&s));
  REQUIRE(!s.caught);
  std::exchange(parked, nullptr).resume();
  REQUIRE(s.caught);
  // awaits_foreign, the catching task and the starter.
  CHECK_EQ(s.found.awaited, 3u);
  CHECK_EQ(s.found.awaiters[0], s.level[1]);
  CHECK_EQ(s.found.awaiters[1], awaiting(s, 0));
}

TEST_CASE("throw-trace: a throw from a foreign awaiter's suspend records the task and those "
          "that await it") {
  seen s;
  vtr::start_detached(catches_foreign<throws_when_suspending>(&s));
  REQUIRE(s.caught);
  CHECK_EQ(s.found.awaited, 3u);
  CHECK_EQ(s.found.awaiters[0], s.level[1]);
  CHECK_EQ(s.found.awaiters[1], awaiting(s, 0));
}

TEST_CASE("throw-trace: a throw from a foreign awaiter's suspend, caught in the coroutine that "
          "awaits it, records that coroutine and its starter") {
  seen s;
  vtr::start_detached(catches_own_suspend(&s));
  REQUIRE(s.caught);
  CHECK_EQ(s.found.awaited, 2u);
  CHECK_EQ(s.found.awaiters[0], s.level[0]);
}

TEST_CASE("throw-trace: a throw from a foreign awaiter's suspend in a task resumed inside "
          "another's run records its own chain, not the other's") {
  seen s;
  vtr::start_detached(parks_then_catches_own_suspend(&s));
  REQUIRE(parked);
  vtr::start_detached(resumes_parked(&s));
  REQUIRE(s.caught);
  // catches_own_suspend, the task that awaits it and that one's starter.
  CHECK_EQ(s.found.awaited, 3u);
  CHECK_EQ(s.found.awaiters[0], s.level[0]);
  CHECK(s.found.awaiters[0] != s.level[1]);
}

TEST_CASE("throw-trace: a task parked by a foreign awaiter whose suspend may throw is current no "
          "longer once it is parked") {
  vtr::start_detached(parks_twice());
  REQUIRE(parked);
  const trace::record first = thrown_outside(); // parked by the one returning nothing
  std::exchange(parked, nullptr).resume();
  REQUIRE(parked);
  const trace::record second = thrown_outside(); // parked by the one returning true
  std::exchange(parked, nullptr).resume();
  CHECK(first.count > 0);
  CHECK_EQ(first.awaited, 0u);
  CHECK(second.count > 0);
  CHECK_EQ(second.awaited, 0u);
}
#else
TEST_CASE("throw-trace: an exception caught in the coroutine that threw it has no awaited "
          "frames") {
  seen s;
  vtr::start_detached(catches_where_thrown(&s));
  REQUIRE(s.caught);
  CHECK(s.found.count > 0);
  CHECK_EQ(s.found.awaited, 0u);
}
#endif

TEST_CASE("throw-trace: a chain longer than max_frames keeps the innermost coroutines and "
          "says it went on") {
  seen s;
  vtr::start_detached(catches_deep(&s, static_cast<int>(trace::max_frames) + 4));
  REQUIRE(s.caught);
  CHECK_EQ(s.found.awaited, trace::max_frames);
  CHECK(s.found.awaited_truncated);
  // Every kept frame is recurse's (the same function, and the same await, at each depth).
  CHECK_EQ(s.found.awaiters[1], s.found.awaiters[trace::max_frames - 1]);
}

TEST_CASE("throw-trace: a chain of exactly max_frames coroutines is kept whole") {
  seen s;
  // recurse(depth) is depth + 1 coroutines; with the catching task and the starter,
  // depth + 3 in all.
  vtr::start_detached(catches_deep(&s, static_cast<int>(trace::max_frames) - 3));
  REQUIRE(s.caught);
  CHECK_EQ(s.found.awaited, trace::max_frames);
  CHECK(!s.found.awaited_truncated);
}
