// vtr::start: a task that nobody waits for, and who hears what it throws; and
// vtr::fixed_frames, the memory that a program names for its coroutines.
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/coro/fixed_frames.hpp>
#include <vtr/coro/start.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {
using vtr::testing::counting_frames;

struct event {
  std::coroutine_handle<> waiter;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiter = h; }
  void await_resume() noexcept {}
  void fire() { std::exchange(waiter, {}).resume(); }
};
vtr::task<void> note(event& on, std::string& log) {
  log += "started ";
  co_await on;
  log += "ended";
}
vtr::task<void> fails(event& on) {
  co_await on;
  throw std::runtime_error("no fuel");
}
vtr::task<void> throws_a_number() {
  throw 7;
  co_return;
}
} // namespace

TEST_CASE("start: the task runs at once, and its frames are gone when it has ended") {
  event on;
  std::string log;
  counting_frames frames;
  vtr::start(std::allocator_arg, frames, note(on, log));
  CHECK_EQ(log, std::string("started "));
  CHECK_EQ(frames.in_use(), std::size_t{1});
  on.fire();
  CHECK_EQ(log, std::string("started ended"));
  CHECK_EQ(frames.in_use(), std::size_t{0});
  vtr::start(note(on, log)); // the same from the default pool
  on.fire();
  CHECK_EQ(log, std::string("started endedstarted ended"));
}

TEST_CASE("start: a failure goes to the handler, as an exception or as a pointer to one") {
  event on;
  std::string heard;
  int calls = 0;
  vtr::start(fails(on), [&](const std::exception& e) {
    heard = e.what();
    ++calls;
  });
  CHECK_EQ(calls, 0);
  on.fire();
  CHECK_EQ(heard, std::string("no fuel"));

  bool number = false;
  vtr::start(throws_a_number(), [&](std::exception_ptr failure) {
    try {
      std::rethrow_exception(std::move(failure));
    } catch (int seven) {
      number = seven == 7;
    }
  });
  CHECK(number);

  std::string log;
  vtr::start(note(on, log), [&](const std::exception&) { ++calls; });
  on.fire();
  CHECK_EQ(calls, 1); // nothing to hear of a task that ended well
}

TEST_CASE("start: a failure that nobody takes ends the program and names its type") {
  event on;
  const auto [ended, said] = vtr::testing::panics_with([&] {
    vtr::start(fails(on));
    on.fire();
  });
  CHECK(ended);
  CHECK(said.find("runtime_error") != std::string::npos);
  const auto [ended_too, said_too] = vtr::testing::panics_with(
      [] { vtr::start(throws_a_number(), [](const std::exception&) {}); });
  CHECK(ended_too);
  CHECK(said_too.find("exception escaped the detached task") != std::string::npos);
}

TEST_CASE("start: without memory for its frame the program ends, and the task never ran") {
  const auto [ended, said] = vtr::testing::panics_with([] {
    vtr::fixed_frames<1, 512> one;
    event on;
    std::string first;
    vtr::start(std::allocator_arg, one, note(on, first));
    vtr::start(std::allocator_arg, one, [] -> vtr::task<void> {
      std::fputs("the second task ran\n", stderr);
      co_return;
    }());
  });
  CHECK(ended);
  CHECK(said.find("out of memory: fixed_frames, ") != std::string::npos);
  CHECK(said.find("the second task ran") == std::string::npos);
}

TEST_CASE("fixed_frames: as many as there are slots, up to their size, and used again") {
  static_assert(vtr::alloc::allocator<vtr::fixed_frames<2, 512>>);
  vtr::fixed_frames<3, 128> frames;
  void* at[3];
  for (int round = 0; round < 3; ++round) {
    for (void*& p : at) {
      p = frames.allocate(128);
      REQUIRE(p != nullptr);
      CHECK_EQ(reinterpret_cast<std::uintptr_t>(p) % 64, std::uintptr_t{0});
    }
    CHECK(at[0] != at[1]);
    CHECK(at[1] != at[2]);
    CHECK(at[0] != at[2]);
    CHECK_EQ(frames.in_use(), std::size_t{3});
    frames.deallocate(at[1], 128);
    void* const again = frames.allocate(16);
    CHECK(again == at[1]);
    for (void* p : at)
      frames.deallocate(p, 128);
    CHECK_EQ(frames.in_use(), std::size_t{0});
  }
  CHECK_EQ(frames.largest(), std::size_t{128});
}

TEST_CASE("fixed_frames: one frame too many, or one that fits no slot, ends the program") {
  using vtr::testing::panics_saying;
  CHECK(panics_saying("out of memory: fixed_frames, 16 bytes", [] {
    vtr::fixed_frames<2, 128> frames;
    (void)frames.allocate(128);
    (void)frames.allocate(128);
    (void)frames.allocate(16);
  }));
  CHECK(panics_saying("out of memory: fixed_frames, 129 bytes", [] {
    vtr::fixed_frames<2, 128> frames;
    (void)frames.allocate(129);
  }));
  CHECK(panics_saying("out of memory: fixed_frames, 64 bytes", [] {
    vtr::fixed_frames<2, 128> frames;
    (void)frames.allocate(64, 128); // no slot is aligned so
  }));
}

namespace {
vtr::task<int> number(std::allocator_arg_t, auto&, event& on, int n) {
  co_await on;
  co_return n;
}
vtr::task<void> add(std::allocator_arg_t, auto& frames, event (&on)[2], int& sum) {
  const auto [a, b] = co_await vtr::when_all(std::allocator_arg, frames,
                                             number(std::allocator_arg, frames, on[0], 3),
                                             number(std::allocator_arg, frames, on[1], 4));
  sum = a + b;
}
} // namespace
TEST_CASE("fixed_frames: hold every frame of a program, the start's and when_all's too") {
  vtr::fixed_frames<6, 512> frames;
  event on[2];
  int sum = 0;
  vtr::start(std::allocator_arg, frames, add(std::allocator_arg, frames, on, sum));
  CHECK_EQ(frames.in_use(), std::size_t{6});
  on[1].fire();
  on[0].fire();
  CHECK_EQ(sum, 7);
  CHECK_EQ(frames.in_use(), std::size_t{0});
  CHECK(frames.largest() > 64);
}

namespace {
template <class Frames>
struct desk { // names its frames once, for all that it runs
  Frames& frames;
  Frames& coroutine_frame_allocator() noexcept { return frames; }
  vtr::task<void> count(event& on, int& sum) {
    co_await on;
    ++sum;
  }
  vtr::task<void> stop(event& on) {
    co_await on;
    throw std::runtime_error("closed");
  }
};
struct plain_desk {
  static vtr::alloc::default_pool coroutine_frame_allocator() noexcept { return {}; }
  vtr::task<void> set(int& to) {
    to = 5;
    co_return;
  }
};
} // namespace
TEST_CASE("start: with an object that names its frames, the start's lies there too") {
  counting_frames frames;
  desk work{frames};
  event on;
  int sum = 0;
  vtr::start(work, work.count(on, sum));
  CHECK_EQ(frames.in_use(), std::size_t{2}); // the start's and count's
  on.fire();
  CHECK_EQ(sum, 1);
  std::string heard;
  vtr::start(work, work.stop(on), [&heard](const std::exception& e) { heard = e.what(); });
  CHECK_EQ(frames.in_use(), std::size_t{2});
  on.fire();
  CHECK_EQ(heard, std::string("closed"));
  CHECK_EQ(frames.in_use(), std::size_t{0});
  plain_desk plain; // its allocator is a value without state
  vtr::start(plain, plain.set(sum));
  CHECK_EQ(sum, 5);
}

TEST_CASE("fixed_frames: gone before its frames are, it panics") {
  CHECK(vtr::testing::panics([] {
    vtr::fixed_frames<1, 64> frames;
    (void)frames.allocate(8);
  }));
}
