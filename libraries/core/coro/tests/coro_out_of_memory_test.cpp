// What coro takes from the default pool ends the program when the pages are used up: a
// coroutine's own frame, the one that starts it, and the table behind `callback`. The test
// brings a page source of its own (one chunk, in place of the build's), so that little work
// uses it up; CMakeLists.txt turns the sanitizers' `::operator new` pages off for it.
#include <vtr/allocators/pages.hpp>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <new>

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
void cool_system_pages(void*, std::size_t) noexcept {}
} // namespace vtr::alloc

namespace {
using vtr::testing::panics_saying;
constexpr const char* said = "out of memory: page heap, ";

// More than the chunk holds of whatever is taken: a loop that gets so far ends, and its case
// fails.
constexpr int too_many = 1 << 20;

// Memory for the tasks' frames from elsewhere, so that only coro's own come from the pool.
struct other_memory {
  void* allocate(std::size_t n, std::size_t = vtr::alloc::natural) noexcept {
    return ::operator new(n, std::align_val_t{64}, std::nothrow);
  }
  void deallocate(void* p, std::size_t, std::size_t = vtr::alloc::natural) noexcept {
    ::operator delete(p, std::align_val_t{64});
  }
};
other_memory elsewhere;

vtr::task<void> waits() { co_await std::suspend_always{}; }
vtr::task<void> waits_elsewhere(std::allocator_arg_t, other_memory&) {
  co_await std::suspend_always{};
}
} // namespace

TEST_CASE("coro out of memory: a coroutine's call ends the program when its frame has no room") {
  CHECK(panics_saying(said, [] {
    for (int i = 0; i < too_many; ++i)
      (void)waits().release();
  }));
}

TEST_CASE("coro out of memory: a detached start ends the program when its frame has no room") {
  CHECK(panics_saying(said, [] {
    for (int i = 0; i < too_many; ++i)
      vtr::start_detached(waits_elsewhere(std::allocator_arg, elsewhere));
  }));
}

TEST_CASE("coro out of memory: a when_all ends the program when its frames have no room") {
  CHECK(panics_saying(said, [] {
    for (int i = 0; i < too_many; ++i)
      new auto(vtr::when_all(waits_elsewhere(std::allocator_arg, elsewhere)));
  }));
}

TEST_CASE("coro out of memory: a callback ends the program when its table cannot grow") {
  CHECK(panics_saying(said, [] {
    int wait = 0;
    for (int i = 0; i < too_many; ++i)
      (void)vtr::detail::list_wait(&wait);
  }));
}
