// What vtr::when_all gives back: the results in the order of the tasks, a failure in their
// place, and every frame and result when it goes early. Its waiting is in coro_test.cpp.
#include <array>
#include <coroutine>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/testing.hpp>

namespace {
using frames_type = vtr::testing::counting_frames;

struct event {
  std::coroutine_handle<> waiter;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiter = h; }
  void await_resume() noexcept {}
  void fire() { std::exchange(waiter, {}).resume(); }
};

// A result that can only be moved, and counts those that live.
struct parcel {
  int weight;
  int* live;
  parcel(int w, int& count) : weight(w), live(&count) { ++count; }
  parcel(parcel&& from) noexcept : weight(from.weight), live(from.live) { ++*live; }
  parcel& operator=(parcel&&) = delete;
  ~parcel() { --*live; }
};

// Every frame of these comes from `frames`, the ones around the tasks too.
vtr::task<int> number(std::allocator_arg_t, frames_type&, event& on, int n) {
  co_await on;
  co_return n;
}
vtr::task<parcel> pack(std::allocator_arg_t, frames_type&, event& on, int& live) {
  co_await on;
  co_return parcel(5, live);
}
vtr::task<void> walk(std::allocator_arg_t, frames_type&, event& on) { co_await on; }
vtr::task<int> fail(std::allocator_arg_t, frames_type&, event& on, const char* why) {
  co_await on;
  throw std::runtime_error(why);
}

struct outcome {
  int number = 0;
  int weight = 0;
  int live_at_end = -1; // parcels, once the await has given its results
  std::string thrown;
  bool resumed = false;
};
vtr::task<void> three(std::allocator_arg_t, frames_type& frames, std::array<event, 3>& on,
                      int& live, outcome& out) {
  try {
    const auto [n, walked, box] = co_await vtr::when_all(
        std::allocator_arg, frames, number(std::allocator_arg, frames, on[0], 7),
        walk(std::allocator_arg, frames, on[1]), pack(std::allocator_arg, frames, on[2], live));
    static_assert(std::is_same_v<decltype(walked), const vtr::nothing>);
    out.number = n;
    out.weight = box.weight;
  } catch (const vtr::out_of_space&) {
    out.thrown = "out of space";
  }
  out.live_at_end = live;
  out.resumed = true;
}
} // namespace

TEST_CASE("coro: when_all gives the results in the order of its tasks, whoever ends first") {
  constexpr std::array<std::array<int, 3>, 6> orders{
      {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}}};
  for (const auto& order : orders) {
    frames_type frames;
    std::array<event, 3> on;
    int live = 0;
    outcome out;
    vtr::start_detached(three(std::allocator_arg, frames, on, live, out));
    for (const int i : order) {
      CHECK(!out.resumed);
      on[static_cast<std::size_t>(i)].fire();
    }
    CHECK(out.resumed);
    CHECK_EQ(out.number, 7);
    CHECK_EQ(out.weight, 5);
    CHECK_EQ(live, 0);
    CHECK_EQ(frames.in_use(), 0u);
    CHECK_EQ(frames.allocations, 7u); // three's, each task's, and one around each
  }
}

namespace {
vtr::task<int> at_once(int n) { co_return n; }
vtr::task<void> add(int& sum) {
  const auto [a, b] = co_await vtr::when_all(at_once(40), at_once(2));
  sum = a + b;
}
} // namespace

TEST_CASE("coro: when_all goes on at once when its tasks do not wait") {
  int sum = 0;
  vtr::start_detached(add(sum));
  CHECK_EQ(sum, 42);
}

namespace {
vtr::task<void> with_failures(std::allocator_arg_t, frames_type& frames, std::array<event, 3>& on,
                              int& live, outcome& out) {
  try {
    (void)co_await vtr::when_all(std::allocator_arg, frames,
                                 pack(std::allocator_arg, frames, on[0], live),
                                 fail(std::allocator_arg, frames, on[1], "one"),
                                 fail(std::allocator_arg, frames, on[2], "two"));
  } catch (const std::runtime_error& e) {
    out.thrown = e.what();
  }
  out.live_at_end = live;
  out.resumed = true;
}
} // namespace

TEST_CASE("coro: a failure among results is rethrown when all have ended, the first one, and the "
          "results go") {
  frames_type frames;
  std::array<event, 3> on;
  int live = 0;
  outcome out;
  vtr::start_detached(with_failures(std::allocator_arg, frames, on, live, out));
  on[2].fire(); // "two" is the first to fail
  on[1].fire();
  CHECK(!out.resumed);
  on[0].fire();
  CHECK(out.resumed);
  CHECK_EQ(out.thrown, std::string("two"));
  CHECK_EQ(out.live_at_end, 0);
  CHECK_EQ(frames.in_use(), 0u);
}

TEST_CASE("coro: destroying a coroutine that waits for results destroys those that are there and "
          "the tasks that still run") {
  for (unsigned fired = 0; fired < 7; ++fired) {
    frames_type frames;
    std::array<event, 3> on;
    int live = 0;
    outcome out;
    const auto waiting = vtr::make_detached(three(std::allocator_arg, frames, on, live, out));
    waiting.resume();
    for (unsigned i = 0; i < 3; ++i)
      if (fired >> i & 1)
        on[i].fire();
    CHECK_EQ(live, static_cast<int>(fired >> 2 & 1)); // the parcel waits for the others
    waiting.destroy();
    CHECK_EQ(live, 0);
    CHECK(!out.resumed);
    CHECK_EQ(frames.in_use(), 0u);
  }
}

TEST_CASE("coro: a when_all refused any one of its frames throws, runs no task and leaves none") {
  // In order: three's own; each task's; the frame around each.
  for (std::size_t given = 1; given <= 6; ++given) {
    frames_type frames;
    std::array<event, 3> on;
    int live = 0;
    outcome out;
    frames.refuse_after = given;
    frames.refusals = 1;
    vtr::start_detached(three(std::allocator_arg, frames, on, live, out));
    CHECK_EQ(frames.refused, 1u);
    CHECK_EQ(out.thrown, std::string("out of space"));
    for (const event& e : on)
      CHECK(!e.waiter);
    CHECK_EQ(frames.in_use(), 0u);
  }
}

namespace {
vtr::task<void> walk_both(std::allocator_arg_t, frames_type& frames, event& a, event& b,
                          bool& done) {
  co_await vtr::when_all(std::allocator_arg, frames, walk(std::allocator_arg, frames, a),
                         walk(std::allocator_arg, frames, b));
  done = true;
}
} // namespace

TEST_CASE("coro: a when_all without results takes its frames from the memory it is given") {
  frames_type frames;
  event a, b;
  bool done = false;
  vtr::start_detached(walk_both(std::allocator_arg, frames, a, b, done));
  CHECK_EQ(frames.allocations, 5u);
  a.fire();
  CHECK(!done);
  b.fire();
  CHECK(done);
  CHECK_EQ(frames.in_use(), 0u);
}
