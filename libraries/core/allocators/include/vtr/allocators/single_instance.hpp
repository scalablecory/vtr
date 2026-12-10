// Single-instance pool (decision 0040): one block, reused. The first allocation takes it
// from the source; every later one returns the same pointer, so a coroutine called again
// and again in a loop gets its frame without an allocator call. deallocate gives nothing
// back (the block is kept for the next allocation); the destructor returns the block to
// the source.
//
// Robust to the uses that break the pattern, without a panic:
//   - a request larger than the block replaces it (the old one goes back to the source);
//   - a request while the block is in use (two live frames from one pool: recursion, or
//     two children of a when_all sharing it) is served by the source directly and freed
//     to it again, counted in fallbacks().
// So deallocate keeps one flag (whether the block is in use) and compares one pointer.
//
// One owner: not thread-safe (it lives with the coroutine, or the loop, that calls the
// child). The source must outlive it: an arena (singleton or not), the default pool, or
// any allocator.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>

namespace vtr::alloc {

template <allocation_source Source = default_pool>
class single_instance_pool {
public:
  explicit single_instance_pool(Source source = {}) noexcept : source_(source) {}
  single_instance_pool(const single_instance_pool&) = delete;
  single_instance_pool& operator=(const single_instance_pool&) = delete;
  ~single_instance_pool() {
    VTR_ASSERT(!in_use_); // the block's user must end first
    if (block_)
      release_to(source_, block_, size_);
  }

  void* allocate(std::size_t n) noexcept {
    if (in_use_) [[unlikely]] {
      ++fallbacks_;
      return source_.allocate(n);
    }
    if (n > size_ || !block_) [[unlikely]] {
      if (block_)
        release_to(source_, block_, size_);
      block_ = source_.allocate(n);
      size_ = block_ ? n : 0;
      if (!block_)
        return nullptr;
      ++acquisitions_;
    }
    in_use_ = true;
    ++allocations_;
    return block_;
  }

  void deallocate(void* p, std::size_t n) noexcept {
    if (!p)
      return;
    if (p == block_) [[likely]] {
      VTR_ASSERT(in_use_ && n <= size_);
      in_use_ = false;
      return;
    }
    release_to(source_, p, n); // a fallback allocation
  }

  [[nodiscard]] bool in_use() const noexcept { return in_use_; }
  [[nodiscard]] std::size_t block_size() const noexcept { return size_; }
  // Allocations served by the block, blocks taken from the source, and allocations sent to
  // the source because the block was in use.
  [[nodiscard]] std::size_t allocations() const noexcept { return allocations_; }
  [[nodiscard]] std::size_t acquisitions() const noexcept { return acquisitions_; }
  [[nodiscard]] std::size_t fallbacks() const noexcept { return fallbacks_; }

private:
  [[no_unique_address]] Source source_;
  void* block_ = nullptr;
  std::size_t size_ = 0;
  bool in_use_ = false;
  std::size_t allocations_ = 0;
  std::size_t acquisitions_ = 0;
  std::size_t fallbacks_ = 0;
};

static_assert(allocator<single_instance_pool<>>);

} // namespace vtr::alloc
