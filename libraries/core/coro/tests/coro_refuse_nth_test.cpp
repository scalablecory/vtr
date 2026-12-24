// The default pool refuses exactly the request that a test names (refuse_nth.hpp): each frame
// of a coroutine in its turn, by a throw, and a detached task's starter, by a false.
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/testing/testing.hpp>

#include <cstddef>
#include <exception>

namespace {
using vtr::alloc::default_pool;
using vtr::refused_frames::refuse_nth;

// Three frames on any compiler: noinline keeps Clang from putting a child's into its caller's.
[[gnu::noinline]] vtr::task<void> step(int& steps) {
  ++steps;
  co_return;
}
[[gnu::noinline]] vtr::task<void> two_steps(int& steps) {
  co_await step(steps);
  co_await step(steps);
}

// Whether the default pool gave a block of N bytes, each way there is to ask it.
template <std::size_t N>
bool gives_by_type() {
  void* p = default_pool::allocate<N>();
  default_pool::deallocate<N>(p);
  return p != nullptr;
}
bool gives(std::size_t n) {
  void* p = default_pool::allocate(n);
  default_pool::deallocate(p, n);
  return p != nullptr;
}
} // namespace

TEST_CASE("refuse_nth: each frame of a coroutine is refused in its turn") {
  // In order: two_steps' own frame, whose call throws here; the starter's, a spawn that says no
  // without a throw; each step's, whose throw ends the task and goes to the hook.
  for (std::size_t n = 1; n <= 5; ++n) {
    int steps = 0;
    struct failed_hook : vtr::detached_hook {
      bool failed = false;
    } hook;
    hook.on_failure = [](vtr::detached_hook* h, std::exception_ptr) noexcept {
      static_cast<failed_hook*>(h)->failed = true;
    };
    bool threw = false, started = false;
    const refuse_nth refusal(n);
    try {
      started = vtr::start_detached(two_steps(steps), &hook);
    } catch (const vtr::out_of_space&) {
      threw = true;
    }
    CHECK_EQ(threw, n == 1);
    CHECK_EQ(started, n > 2);
    CHECK_EQ(hook.failed, n == 3 || n == 4);
    CHECK_EQ(steps, n == 5 ? 2 : n == 4 ? 1 : 0);
    CHECK_EQ(refusal.refused(), n == 5 ? 0u : 1u);
  }
}

TEST_CASE("refuse_nth: every way to ask the pool counts, and one request is refused") {
  {
    const refuse_nth refusal(3);
    CHECK(gives(64));
    CHECK(gives_by_type<64>());
    CHECK(!gives(64));
    CHECK(gives(64));
    CHECK_EQ(refusal.refused(), 1u);
  }
  {
    const refuse_nth refusal(1);
    CHECK(!gives_by_type<64>());
    CHECK(gives_by_type<64>());
  }
  {
    const refuse_nth refusal(2); // blocks too large for a bucket too
    CHECK(gives(std::size_t{1} << 20));
    CHECK(!gives(std::size_t{1} << 20));
  }
}

TEST_CASE("refuse_nth: with a count the pool stays empty, until the object ends") {
  {
    const refuse_nth refusal(2, refuse_nth::every_later);
    CHECK(gives(64));
    for (int i = 0; i < 5; ++i)
      CHECK(!gives(64));
    CHECK_EQ(refusal.refused(), 5u);
  }
  CHECK(gives(64));
}
