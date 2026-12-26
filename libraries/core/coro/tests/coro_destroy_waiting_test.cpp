// A task destroyed while it waits for one that was made outside of it: nothing goes on in its
// frame. The frames whose end is watched lie in memory of the test's own, which stays, with
// something in it that says when a coroutine is resumed there.
#include <array>
#include <coroutine>
#include <cstddef>
#include <cstring>
#include <optional>
#include <utility>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/testing.hpp>

namespace {

int resumed_after_free = 0;
int live_frames = 0;

// Memory for one frame each time, used once. What it gets back it fills with a frame that
// counts when it is resumed, whose two functions are its first two words (async_frame.hpp),
// and `written_after_free` says whether anything wrote to one since.
struct watched_frames {
  using functions = std::array<void (*)(void*), 2>;
  struct place {
    alignas(64) std::array<std::byte, 1024> bytes;
    bool used = false;
    bool freed = false;
  };
  std::array<place, 4> places{};

  static functions counting() noexcept {
    void (*const count)(void*) = [](void*) { ++resumed_after_free; };
    return {count, count};
  }
  [[nodiscard]] bool written_after_free() const noexcept {
    const functions expected = counting();
    for (const place& p : places) {
      if (!p.freed)
        continue;
      if (std::memcmp(p.bytes.data(), expected.data(), sizeof expected) != 0)
        return true;
      for (std::size_t i = sizeof expected; i < p.bytes.size(); ++i)
        if (p.bytes[i] != std::byte{0xa5})
          return true;
    }
    return false;
  }

  void* allocate(std::size_t bytes, std::size_t /*alignment*/) noexcept {
    for (place& p : places)
      if (!p.used && bytes <= p.bytes.size()) {
        p.used = true;
        ++live_frames;
        return p.bytes.data();
      }
    return nullptr;
  }
  void deallocate(void* at, std::size_t /*bytes*/, std::size_t /*alignment*/) noexcept {
    --live_frames;
    for (place& p : places)
      if (p.bytes.data() == at) {
        p.freed = true;
        p.bytes.fill(std::byte{0xa5});
        const functions in_it = counting();
        std::memcpy(p.bytes.data(), in_it.data(), sizeof in_it);
      }
  }
};

struct counted {
  int* destroyed;
  explicit counted(int& at) : destroyed(&at) {}
  counted(const counted&) = delete;
  counted& operator=(const counted&) = delete;
  ~counted() { ++*destroyed; }
};

using answer = std::optional<vtr::callback_done<int>>;

// Not inlined, so that an optimizing Clang cannot place their frames in the test's own.
[[gnu::noinline]] vtr::task<int> asks(std::allocator_arg_t, watched_frames&, answer& done,
                                      int& gone) {
  const counted local(gone);
  co_return co_await vtr::callback<int>([&](auto d) { done.emplace(d); });
}
[[gnu::noinline]] vtr::task<void> waits_for(std::allocator_arg_t, watched_frames&,
                                            vtr::task<int>& other, int& result) {
  result = co_await std::move(other);
}
[[gnu::noinline]] vtr::task<void> waits_for_two(std::allocator_arg_t, watched_frames&,
                                                vtr::task<int>& other, vtr::task<int>& another,
                                                int& result) {
  const auto [a, b] = co_await vtr::when_all(std::move(other), std::move(another));
  result = a + b;
}
vtr::task_awaiter<int> as_awaiter(vtr::task<int>& other) {
  return vtr::task_awaiter<int>(std::move(other));
}
[[gnu::noinline]] vtr::task<void> waits_through_an_awaiter(std::allocator_arg_t, watched_frames&,
                                                           vtr::task<int>& other, int& result) {
  result = co_await as_awaiter(other);
}

struct fresh_counts {
  fresh_counts() { resumed_after_free = live_frames = 0; }
};

} // namespace

TEST_CASE("coro: a task destroyed while it waits for one made outside is not gone on with") {
  const fresh_counts fresh;
  watched_frames frames;
  answer done;
  int gone = 0;
  int result = 0;
  {
    vtr::task<int> other = asks(std::allocator_arg, frames, done, gone);
    {
      const vtr::task<void> waiting = waits_for(std::allocator_arg, frames, other, result);
      waiting.handle().resume();
      REQUIRE(done.has_value());
      CHECK(gone == 0);
    }
    CHECK(gone == 1); // the one it waited for went with it
    CHECK(!other.valid());
    (*done)(7); // too late
    CHECK(resumed_after_free == 0);
  }
  CHECK(result == 0);
  CHECK(gone == 1);
  CHECK(live_frames == 0);
  CHECK(!frames.written_after_free());
}

TEST_CASE("coro: a task that is waited for goes on when the variable it was in is destroyed") {
  const fresh_counts fresh;
  watched_frames frames;
  answer done;
  int gone = 0;
  int result = 0;
  {
    std::optional<vtr::task<int>> other = asks(std::allocator_arg, frames, done, gone);
    const vtr::task<void> waiting = waits_for(std::allocator_arg, frames, *other, result);
    waiting.handle().resume();
    REQUIRE(done.has_value());
    other.reset();
    CHECK(gone == 0);
    (*done)(7);
    CHECK(result == 7);
  }
  CHECK(resumed_after_free == 0);
  CHECK(gone == 1);
  CHECK(live_frames == 0);
  CHECK(!frames.written_after_free());
}

TEST_CASE("coro: a task made outside and waited for to its end gives its result") {
  const fresh_counts fresh;
  watched_frames frames;
  answer done;
  int gone = 0;
  int result = 0;
  {
    vtr::task<int> other = asks(std::allocator_arg, frames, done, gone);
    const vtr::task<void> waiting = waits_for(std::allocator_arg, frames, other, result);
    waiting.handle().resume();
    REQUIRE(done.has_value());
    (*done)(7);
    CHECK(result == 7);
    CHECK(waiting.done());
    CHECK(live_frames == 1); // the other one's is freed once its result is read
  }
  CHECK(resumed_after_free == 0);
  CHECK(gone == 1);
  CHECK(live_frames == 0);
  CHECK(!frames.written_after_free());
}

TEST_CASE("coro: a task destroyed while it waits in a when_all or through a task_awaiter for one "
          "made outside") {
  for (const bool all : {false, true}) {
    const fresh_counts fresh;
    watched_frames frames;
    answer done;
    answer second;
    int gone = 0;
    int result = 0;
    {
      vtr::task<int> other = asks(std::allocator_arg, frames, done, gone);
      vtr::task<int> another = asks(std::allocator_arg, frames, second, gone);
      {
        const vtr::task<void> waiting =
            all ? waits_for_two(std::allocator_arg, frames, other, another, result)
                : waits_through_an_awaiter(std::allocator_arg, frames, other, result);
        waiting.handle().resume();
        REQUIRE(done.has_value());
      }
      (*done)(7);
      if (second)
        (*second)(8);
      CHECK(resumed_after_free == 0);
    }
    CHECK(result == 0);
    CHECK(gone == (all ? 2 : 1)); // one that never ran has made no local
    CHECK(live_frames == 0);
    CHECK(!frames.written_after_free());
  }
}
