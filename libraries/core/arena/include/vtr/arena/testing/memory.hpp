// Fault injection for code that takes an alloc::arena (decision 0114 item 6): an
// arena_memory whose heap counts blocks, fails the k-th take, refuses every take, refuses a
// take while `max_live` blocks are out, and poisons a block with 0xdd before freeing it.
//
// With no pool and `page_bytes` 0 (the default here) no request fits a page, so every
// allocation of one byte or more is a run of its own: the k-th take is the k-th
// allocation, and `fail_at = k` fails exactly that site. A clean run's `takes` is the
// number of sites. Hosted or freestanding: blocks come from the global aligned operator new.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <vtr/arena/arena.hpp>

namespace vtr::alloc::testing {

// An arena_memory over a counting, failing, poisoning heap. Neither copied nor moved: the
// memory points at it. Every arena over it must be released before it is destroyed.
class test_memory {
public:
  // Pages from `pages` when given (taken from the pool, not counted here), else every
  // request a run (page_bytes 0); `page_bytes` above 0 makes heap pages of that size. No
  // spare page is kept (memory().keep_spare false), so every heap page taken is a take
  // here; a test of the spare sets memory().keep_spare.
  explicit test_memory(vtr::buffer_pool* pages = nullptr, std::size_t page_bytes = 0) noexcept {
    memory_.pages = pages;
    memory_.page_bytes = page_bytes;
    memory_.keep_spare = false;
    memory_.take = &take;
    memory_.give = &give;
    memory_.ctx = this;
  }
  test_memory(const test_memory&) = delete;
  test_memory& operator=(const test_memory&) = delete;

  // What arenas draw from; its `stats` are the arenas' counts.
  [[nodiscard]] arena_memory& memory() noexcept { return memory_; }
  operator arena_memory&() noexcept { return memory_; } // NOLINT(google-explicit-constructor)

  std::size_t fail_at = 0;         // the take (counted from 1) that fails; 0: none
  bool none = false;               // refuse every take
  std::size_t max_live = SIZE_MAX; // refuse a take while this many blocks are out
  std::size_t takes = 0;           // takes asked for, refused ones included
  std::size_t gives = 0;           // blocks given back
  std::size_t refused = 0;         // takes refused (fail_at, none or max_live)
  std::size_t live = 0;            // blocks out now
  std::size_t live_bytes = 0;      // their bytes

private:
  static void* take(void* ctx, std::size_t bytes, std::size_t align) noexcept {
    auto* self = static_cast<test_memory*>(ctx);
    ++self->takes;
    if (self->none || self->takes == self->fail_at || self->live >= self->max_live) {
      ++self->refused;
      return nullptr;
    }
    void* p = ::operator new(bytes, std::align_val_t{align}, std::nothrow);
    if (p != nullptr) {
      ++self->live;
      self->live_bytes += bytes;
    }
    return p;
  }
  static void give(void* ctx, void* p, std::size_t bytes, std::size_t align) noexcept {
    auto* self = static_cast<test_memory*>(ctx);
    ++self->gives;
    --self->live;
    self->live_bytes -= bytes;
    std::memset(p, 0xdd, bytes);
    ::operator delete(p, std::align_val_t{align});
  }

  arena_memory memory_{};
};

} // namespace vtr::alloc::testing
