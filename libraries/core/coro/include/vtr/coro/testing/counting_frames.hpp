// A frame allocator for tests that counts its calls: pass it to a coroutine as
// `std::allocator_arg, frames` (vtr/coro/frame.hpp) and compare the counts with the
// frames the coroutine should take. A frame whose allocation the compiler elided (HALO)
// is not counted, which is what `coro_elide_test` and the executor's elision cases check.
// Frames come from the default pool. Not thread-safe.
#pragma once

#include <cstddef>
#include <vtr/allocators/pool.hpp>

namespace vtr::testing {

// Counts the frames allocated and freed through it.
struct counting_frames {
  std::size_t allocations = 0; // allocate calls
  std::size_t frees = 0;       // deallocate calls
  void* allocate(std::size_t size, std::size_t align) noexcept {
    ++allocations;
    return alloc::default_pool::allocate(size, align);
  }
  void deallocate(void* frame, std::size_t size, std::size_t align) noexcept {
    ++frees;
    alloc::default_pool::deallocate(frame, size, align);
  }
};

// Whether this build elides an immediately awaited task's frame: an optimizing Clang 20
// or later. Not derived from VTR_CORO_AWAIT_ELIDABLE, so a build that loses the
// attribute fails the tests that expect elision.
#if defined(__clang__) && __clang_major__ >= 20 && defined(__OPTIMIZE__)
inline constexpr bool elides_awaited_frames = true;
#else
inline constexpr bool elides_awaited_frames = false;
#endif

} // namespace vtr::testing
