// An allocator with a limit: it refuses what would bring the bytes that are out above it.
// For what strangers make a program allocate: the one allocator that answers nullptr, and a
// container on it throws out_of_space (std_adapter.hpp). The limit is the program's; where
// the memory below it is out, the program ends as everywhere.
//
//   constinit vtr::alloc::limited<> uploads(64 * 1024);
//   using upload = std::vector<char, alloc::std_allocator<char, alloc::global<uploads>>>;
//
// (global: first_of.hpp.) One for each visitor can take from one for all of them:
//   vtr::alloc::limited<alloc::global<uploads>> hers(16 * 1024);
#pragma once

#include <atomic>
#include <cstddef>
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>

namespace vtr::alloc {

// Memory from `Memory`, at most `bytes` at a time, counted as they are asked for: what
// Memory rounds up or keeps for itself is not in it. It must outlive every block and every
// container on it. As thread-safe as Memory: Sync guards the count alone, and is
// `concurrent` in a hosted build and in one for several CPUs.
template <allocator Memory = default_pool,
          sync_policy Sync =
              std::conditional_t<(__STDC_HOSTED__ || VTR_ALLOC_MAX_CPUS > 1), concurrent, local>>
class limited {
public:
  static constexpr bool can_refuse = true;

  constexpr explicit limited(std::size_t bytes, Memory memory = {}) noexcept
      : left_(bytes), memory_(memory) {}
  limited(const limited&) = delete;
  limited& operator=(const limited&) = delete;

  void* allocate(std::size_t bytes, std::size_t align = natural) noexcept {
    // Taken from the limit first: two threads that both saw room could else both have it.
    std::size_t before = left_.load(std::memory_order_relaxed);
    do {
      if (bytes > before)
        return nullptr;
    } while (!left_.compare_exchange_weak(before, before - bytes, std::memory_order_relaxed));
    void* block = memory_.allocate(bytes, align);
    if constexpr (vtr::alloc::can_refuse<Memory>) // a limit within a limit
      if (!block)
        left_.fetch_add(bytes, std::memory_order_relaxed);
    return block;
  }
  void deallocate(void* block, std::size_t bytes, std::size_t align = natural) noexcept {
    if (!block)
      return;
    memory_.deallocate(block, bytes, align);
    left_.fetch_add(bytes, std::memory_order_relaxed);
  }

  // How many bytes it would still give; with threads, a moment ago.
  [[nodiscard]] std::size_t left() const noexcept { return left_.load(std::memory_order_relaxed); }

private:
  typename Sync::template atomic<std::size_t> left_;
  [[no_unique_address]] Memory memory_;
};

} // namespace vtr::alloc
