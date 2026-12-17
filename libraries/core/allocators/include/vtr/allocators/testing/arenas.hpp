// An arena for tests of code that takes a caller's arena (decision 0100 item 9): one whose
// k-th allocation fails, so that a test can exhaust every allocation site in turn. Storage
// is its own (a fixed array): it is for hosted tests, not images. A server's request
// arenas are tested over alloc::testing::test_memory (vtr/arena/testing/memory.hpp).
#pragma once

#include <array>
#include <cstddef>
#include <vtr/allocators/arena.hpp>

namespace vtr::alloc::testing {

// An arena over `Bytes` bytes of its own whose `fail_at`-th allocation fails (0: none);
// `allocations` counts the calls. Marks and rewinds as its span_arena does. Neither copied
// nor moved: its span_arena points into it.
template <std::size_t Bytes = 1024>
struct failing_arena : arena_operations {
  explicit failing_arena(unsigned failing = 0) noexcept : fail_at(failing) {}
  failing_arena(const failing_arena&) = delete;
  failing_arena& operator=(const failing_arena&) = delete;

  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    return ++allocations == fail_at ? nullptr : inner.allocate(bytes, align);
  }
  [[nodiscard]] span_arena::mark_t mark() const noexcept { return inner.mark(); }
  void rewind(span_arena::mark_t to) noexcept { inner.rewind(to); }
  // Whether `where` points into this arena's storage.
  [[nodiscard]] bool holds(const void* where) const noexcept {
    const auto* b = static_cast<const std::byte*>(where);
    return b >= room.data() && b < room.data() + room.size();
  }

  alignas(16) std::array<std::byte, Bytes> room{};
  span_arena inner{room};
  unsigned fail_at;         // the allocation that fails, counted from 1 (0: none)
  unsigned allocations = 0; // calls so far
};

} // namespace vtr::alloc::testing
