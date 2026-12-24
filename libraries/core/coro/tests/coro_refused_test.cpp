// The default pool runs out where coro itself takes frames from it: `when_all`'s wrappers,
// partway, and a detached task's starter. Nothing of what was made may stay behind. The
// test brings its own system page source (one chunk, in place of the build's), so that the
// pool can be emptied; CMakeLists.txt turns the sanitizers' `::operator new` pages off for
// it.
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/testing.hpp>

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace {
constexpr std::size_t chunk = VTR_ALLOC_PAGE_CHUNK_BYTES;
std::byte room[2 * chunk]; // holds one chunk aligned to its size
bool taken = false;
} // namespace

namespace vtr::alloc {
void* take_system_chunks(std::size_t bytes, std::size_t align) noexcept {
  if (taken || bytes != chunk || align > chunk)
    return nullptr;
  taken = true;
  return room + (chunk - reinterpret_cast<std::uintptr_t>(room) % chunk) % chunk;
}
void give_system_chunks(void*, std::size_t) noexcept { taken = false; }
} // namespace vtr::alloc

namespace {
using vtr::alloc::default_pool;

// Memory for the tasks' frames, which the empty default pool cannot give. Never reused.
struct task_frames {
  alignas(64) std::array<std::byte, 65536> bytes;
  std::size_t used = 0;
  int in_use = 0;
  void* allocate(std::size_t n, std::size_t align = vtr::alloc::natural) noexcept {
    const std::size_t a = vtr::alloc::resolve_alignment(n, align);
    const std::size_t start = (used + a - 1) & ~(a - 1);
    if (n > bytes.size() - start)
      return nullptr;
    used = start + n;
    ++in_use;
    return &bytes[start];
  }
  void deallocate(void*, std::size_t, std::size_t = vtr::alloc::natural) noexcept { --in_use; }
};

[[gnu::noinline]] vtr::task<void> count_run(std::allocator_arg_t, task_frames&, int& ran) {
  ++ran;
  co_return;
}

// Everything the default pool still has, for as long as this lives.
struct emptied_pool {
  std::vector<std::pair<void*, std::size_t>> blocks;
  emptied_pool() {
    for (std::size_t n = chunk; n >= 4096; n /= 2)
      take(n);
    for (std::size_t n = 2048; n != 0; n -= 16)
      take(n);
  }
  emptied_pool(const emptied_pool&) = delete;
  emptied_pool& operator=(const emptied_pool&) = delete;
  ~emptied_pool() {
    for (const auto& [p, n] : blocks)
      default_pool::deallocate(p, n);
  }

private:
  void take(std::size_t n) {
    while (void* p = default_pool::allocate(n))
      blocks.emplace_back(p, n);
  }
};
} // namespace

TEST_CASE("coro refused: a when_all refused its second wrapper frame frees the first and the "
          "tasks") {
  static task_frames frames;
  int ran = 0, second_refused = 0;
  // A wrapper's frame size is the compiler's, so each size has its turn at being the one
  // block the pool can give.
  std::array<void*, 32> one_of_each;
  for (std::size_t i = 0; i < one_of_each.size(); ++i) {
    one_of_each[i] = default_pool::allocate(16 * (i + 1));
    REQUIRE(one_of_each[i] != nullptr);
  }
  const emptied_pool empty;
  for (std::size_t i = 0; i < one_of_each.size(); ++i) {
    const std::size_t size = 16 * (i + 1);
    void* const only = one_of_each[i];
    default_pool::deallocate(only, size);
    const auto before = default_pool::stats().allocations;
    bool threw = false;
    try {
      auto all = vtr::when_all(count_run(std::allocator_arg, frames, ran),
                               count_run(std::allocator_arg, frames, ran),
                               count_run(std::allocator_arg, frames, ran));
    } catch (const vtr::out_of_space&) {
      threw = true;
    }
    CHECK(threw);
    second_refused += default_pool::stats().allocations - before == 1;
    CHECK_EQ(frames.in_use, 0);
    CHECK(default_pool::allocate(size) == only); // the block was free again
  }
  for (std::size_t i = 0; i < one_of_each.size(); ++i)
    default_pool::deallocate(one_of_each[i], 16 * (i + 1));
  CHECK(second_refused > 0); // one size was the wrapper's
  CHECK_EQ(ran, 0);
}

TEST_CASE("coro refused: a detached start refused its starter's frame says so and frees the "
          "task") {
  static task_frames frames;
  int ran = 0;
  struct counting_hook : vtr::detached_hook {
    int calls = 0;
  } hook;
  hook.on_done = [](vtr::detached_hook* self) noexcept {
    ++static_cast<counting_hook*>(self)->calls;
  };
  {
    const emptied_pool empty;
    CHECK(!vtr::start_detached(count_run(std::allocator_arg, frames, ran), &hook));
    CHECK(!vtr::make_detached(count_run(std::allocator_arg, frames, ran), &hook));
  }
  CHECK_EQ(frames.in_use, 0);
  CHECK_EQ(ran, 0);
  CHECK_EQ(hook.calls, 0);
  CHECK(vtr::start_detached(count_run(std::allocator_arg, frames, ran), &hook)); // room again
  CHECK_EQ(ran, 1);
  CHECK_EQ(hook.calls, 1);
}
