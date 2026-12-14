// Arenas for tests of code that takes a caller's arena (decision 0100 item 9): one whose
// k-th allocation fails, and an arena source that counts what it lends and gets back, fails
// the k-th allocation of each loan, and poisons what is given back, so that a test can
// exhaust every allocation site in turn and catch a view kept into a returned arena.
// Storage is their own (fixed arrays): they are for hosted tests, not images.
#pragma once

#include <array>
#include <cstddef>
#include <cstring>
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

// An arena source of `Slots` arenas of `Bytes` bytes each (alloc::arena_source). It counts
// the arenas it lent and got back, lends at most `at_once` at a time and none with `none`,
// and fails the `fail_at`-th allocation of each loan (0: none). An allocation from an arena
// not lent counts in `stray` (a request using an arena it gave back), and a returned
// arena's bytes are overwritten with 0xdd, so what a request kept there reads as garbage.
// Large: hold it on the heap (std::make_unique) unless Slots * Bytes is small.
template <std::size_t Slots = 4, std::size_t Bytes = 12 * 1024>
struct test_arenas {
  // One of the source's arenas.
  struct arena_type {
    void* allocate(std::size_t bytes, std::size_t align) noexcept {
      if (!lent)
        ++owner->stray;
      if (++allocations == owner->fail_at)
        return nullptr;
      return region.allocate(bytes, align);
    }
    [[nodiscard]] span_arena::mark_t mark() const noexcept { return region.mark(); }
    void rewind(span_arena::mark_t to) noexcept { region.rewind(to); }
    // Whether `where` points into this arena.
    [[nodiscard]] bool holds(const void* where) const noexcept {
      const auto* b = static_cast<const std::byte*>(where);
      return b >= mem && b < mem + Bytes;
    }

    alignas(16) std::byte mem[Bytes];
    span_arena region{mem};
    test_arenas* owner = nullptr; // set once by the source
    bool lent = false;            // between acquire() and release()
    unsigned allocations = 0;     // in this loan
  };

  test_arenas() noexcept {
    for (arena_type& a : arenas)
      a.owner = this;
  }
  test_arenas(const test_arenas&) = delete;
  test_arenas& operator=(const test_arenas&) = delete;

  arena_type* acquire() noexcept {
    if (none || lent - returned >= at_once)
      return nullptr;
    for (arena_type& a : arenas)
      if (!a.lent) {
        a.lent = true;
        a.region.reset();
        a.allocations = 0;
        ++lent;
        return &a;
      }
    return nullptr;
  }
  void release(arena_type* arena) noexcept {
    arena->lent = false;
    std::memset(arena->mem, 0xdd, Bytes);
    ++returned;
  }
  // Whether `where` points into any of the arenas.
  [[nodiscard]] bool holds(const void* where) const noexcept {
    for (const arena_type& a : arenas)
      if (a.holds(where))
        return true;
    return false;
  }

  std::array<arena_type, Slots> arenas;
  unsigned lent = 0, returned = 0, stray = 0; // arenas lent and given back; stray allocations
  unsigned fail_at = 0;                       // the failing allocation of each loan (0: none)
  unsigned at_once = Slots;                   // arenas out at once, at most
  bool none = false;                          // lend nothing
};

} // namespace vtr::alloc::testing
