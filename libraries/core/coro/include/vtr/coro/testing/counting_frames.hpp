// A frame allocator for tests that counts its calls: pass it to a coroutine as
// `std::allocator_arg, frames` (vtr/coro/frame.hpp), or name it as a component's frame
// source, and compare the counts with the frames the code should take: how many, how many
// at once, the largest, and none left once it is done. A frame whose allocation the
// compiler elided (HALO) is not counted, which is what `coro_elide_test` and the
// executor's elision cases check. Frames come from the default pool. It can also refuse
// frames, as an allocator does whose limit is reached (`refusals`). Not thread-safe.
#pragma once

#include <cstddef>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>

namespace vtr::testing {

// Counts the frames allocated and freed through it. Every field is changed only by
// allocate and deallocate.
struct counting_frames {
  static constexpr bool can_refuse = true;
  std::size_t allocations = 0;      // allocate calls
  std::size_t frees = 0;            // deallocate calls
  std::size_t high_water = 0;       // the most allocated and not yet freed at once
  std::size_t largest = 0;          // the largest size asked for, the trailer included
  std::size_t aligned_requests = 0; // allocate calls with other than alloc::natural
  // Refusals to make: after `refuse_after` more frames, the next `refusals` allocate calls return
  // nullptr (a limit that is reached), each counted down and in `refused`, not `allocations`. Set
  // by the test; allocate counts them down.
  std::size_t refuse_after = 0, refusals = 0, refused = 0;
  void* allocate(std::size_t size, std::size_t align = alloc::natural) noexcept {
    if (refusals != 0) {
      if (refuse_after == 0) {
        --refusals;
        ++refused;
        return nullptr;
      }
      --refuse_after;
    }
    ++allocations;
    if (in_use() > high_water)
      high_water = in_use();
    if (size > largest)
      largest = size;
    if (align != alloc::natural)
      ++aligned_requests;
    return alloc::default_pool::allocate(size, align);
  }
  void deallocate(void* frame, std::size_t size, std::size_t align = alloc::natural) noexcept {
    ++frees;
    alloc::default_pool::deallocate(frame, size, align);
  }
  // Frames allocated and not yet freed.
  [[nodiscard]] std::size_t in_use() const noexcept { return allocations - frees; }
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
