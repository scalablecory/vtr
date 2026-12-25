// Frame elision (HALO) of immediately awaited tasks, counted through a frame allocator:
// `task` and `when_all` are marked `VTR_CORO_AWAIT_ELIDABLE`, so an optimizing Clang 20
// places a child awaited at once (`co_await f(...)`, `co_await when_all(f(), g())`) in its
// caller's frame and calls no allocator for it. GCC, and Clang without optimization,
// allocate one frame per call; the cases check that count there. A loss of elision on
// Clang fails here, not only as a slower benchmark.
#include <coroutine>
#include <cstddef>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/testing.hpp>

namespace {

using vtr::testing::counting_frames;
constexpr bool elides = vtr::testing::elides_awaited_frames;

struct thrown {
  int code;
};

// Read through a volatile, so the compiler keeps the throwing path in every frame.
volatile bool child_throws = false;

vtr::task<int> child(std::allocator_arg_t, counting_frames&, int x) {
  if (child_throws)
    throw thrown{x};
  co_return x + 1;
}

// Awaits `count` children at once, one after another; a child's throw is caught here.
vtr::task<void> awaits_children(std::allocator_arg_t, counting_frames& frames, int count,
                                int* out_value, int* out_caught) {
  int v = 0;
  for (int i = 0; i < count; ++i) {
    try {
      v = co_await child(std::allocator_arg, frames, v);
    } catch (const thrown& e) {
      *out_caught += 1;
      v = e.code;
    }
  }
  *out_value = v;
}

vtr::task<void> adds(std::allocator_arg_t, counting_frames&, int x, int* out_sum) {
  *out_sum += x;
  co_return;
}

vtr::task<void> joins_two(std::allocator_arg_t, counting_frames& frames, int* out_sum) {
  co_await vtr::when_all(adds(std::allocator_arg, frames, 2, out_sum),
                         adds(std::allocator_arg, frames, 3, out_sum));
}

vtr::task<void> joins_results(std::allocator_arg_t, counting_frames& frames, int* out_sum) {
  const auto [a, b] = co_await vtr::when_all(child(std::allocator_arg, frames, 1),
                                             child(std::allocator_arg, frames, 2));
  *out_sum = a + b;
}

// A manual event, so a test suspends a child and destroys its caller meanwhile.
struct manual_event {
  std::coroutine_handle<> waiter;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiter = h; }
  void await_resume() noexcept {}
};

// Counts its destruction, so a test sees the elided frame's locals destroyed.
struct destroyed_mark {
  int* count;
  ~destroyed_mark() { ++*count; }
};

vtr::task<void> waits(std::allocator_arg_t, counting_frames&, manual_event& e, int* destroyed) {
  const destroyed_mark mark{destroyed};
  co_await e;
}

vtr::task<void> awaits_waiting_child(std::allocator_arg_t, counting_frames& frames, manual_event& e,
                                     int* destroyed) {
  co_await waits(std::allocator_arg, frames, e, destroyed);
}

} // namespace

TEST_CASE("coro: a child awaited at once takes no frame of its own under optimizing Clang") {
  counting_frames frames;
  int value = 0;
  int caught = 0;
  vtr::start_detached(awaits_children(std::allocator_arg, frames, 10, &value, &caught));
  CHECK_EQ(value, 10);
  CHECK_EQ(caught, 0);
  // The caller's frame, plus one per child where the child is not elided.
  CHECK_EQ(frames.allocations, (elides ? std::size_t{1} : std::size_t{11}));
  CHECK_EQ(frames.frees, frames.allocations);
}

TEST_CASE("coro: a throw out of an elided child reaches the caller's catch") {
  counting_frames frames;
  int value = 0;
  int caught = 0;
  child_throws = true;
  vtr::start_detached(awaits_children(std::allocator_arg, frames, 3, &value, &caught));
  child_throws = false;
  CHECK_EQ(caught, 3);
  CHECK_EQ(value, 0);
  CHECK_EQ(frames.allocations, (elides ? std::size_t{1} : std::size_t{4}));
  CHECK_EQ(frames.frees, frames.allocations);
}

TEST_CASE("coro: when_all's children awaited at once take no frames of their own under optimizing "
          "Clang") {
  for (const auto joins : {joins_two, joins_results}) {
    counting_frames frames;
    int sum = 0;
    vtr::start_detached(joins(std::allocator_arg, frames, &sum));
    CHECK_EQ(sum, 5);
    // when_all's own wrapper frames come from the default pool and are not counted.
    CHECK_EQ(frames.allocations, (elides ? std::size_t{1} : std::size_t{3}));
    CHECK_EQ(frames.frees, frames.allocations);
  }
}

TEST_CASE("coro: destroying a caller suspended in an elided child destroys the child once") {
  counting_frames frames;
  manual_event e;
  int destroyed = 0;
  std::size_t children = 0;
  {
    // Clang may elide the caller's own frame onto this function's stack (it is created
    // and destroyed here), so only the child's allocation is counted.
    auto caller = awaits_waiting_child(std::allocator_arg, frames, e, &destroyed);
    const std::size_t before = frames.allocations;
    caller.handle().resume();
    children = frames.allocations - before;
    REQUIRE(e.waiter);
    CHECK_EQ(destroyed, 0);
  }
  CHECK_EQ(destroyed, 1);
  CHECK_EQ(children, (elides ? std::size_t{0} : std::size_t{1}));
  CHECK_EQ(frames.frees, frames.allocations);
}
