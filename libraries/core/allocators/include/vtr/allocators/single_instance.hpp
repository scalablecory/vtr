// Single-instance pool (decision 0040): one block, reused. The first allocation takes it
// from the source; every later one returns the same pointer, so a coroutine called again
// and again in a loop gets its frame without an allocator call. deallocate gives nothing
// back (the block is kept for the next allocation); the destructor returns the block to
// the source.
//
// Robust to the uses that break the pattern, without a panic:
//   - a request larger than the block, or aligned beyond it, replaces it (the old one goes
//     back to the source);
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
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>

namespace vtr::alloc {

template <allocation_source Source = default_pool>
class single_instance_pool {
public:
  single_instance_pool() noexcept
    requires std::is_default_constructible_v<Source>
      : source_{} {}
  explicit single_instance_pool(Source source) noexcept : source_(source) {}
  single_instance_pool(const single_instance_pool&) = delete;
  single_instance_pool& operator=(const single_instance_pool&) = delete;
  ~single_instance_pool() {
    VTR_ASSERT(!in_use_); // the block's user must end first
    if (block_)
      release_to(source_, block_, size_, align_);
  }

  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    if (!valid_alignment(align)) [[unlikely]]
      return nullptr;
    const std::size_t a = resolve_alignment(n, align);
    if (in_use_) [[unlikely]] {
      ++fallbacks_;
      return source_.allocate(n, a);
    }
    if (n > size_ || a > align_ || !block_) [[unlikely]] {
      if (block_)
        release_to(source_, block_, size_, align_);
      // Taken at the larger of the two alignments, so a later request of the old one fits.
      const std::size_t keep = a > align_ ? a : align_;
      const std::size_t bytes = n > size_ ? n : size_;
      block_ = source_.allocate(bytes, keep);
      size_ = block_ ? bytes : 0;
      align_ = block_ ? keep : 0;
      if (!block_)
        return nullptr;
      ++acquisitions_;
    }
    in_use_ = true;
    ++allocations_;
    return block_;
  }

  void deallocate(void* p, std::size_t n, std::size_t align = natural) noexcept {
    if (!p)
      return;
    if (p == block_) [[likely]] {
      VTR_ASSERT(in_use_ && n <= size_);
      in_use_ = false;
      return;
    }
    release_to(source_, p, n, resolve_alignment(n, align)); // a fallback allocation
  }

  [[nodiscard]] bool in_use() const noexcept { return in_use_; }
  [[nodiscard]] std::size_t block_size() const noexcept { return size_; }
  [[nodiscard]] std::size_t block_alignment() const noexcept { return align_; }
  // Allocations served by the block, blocks taken from the source, and allocations sent to
  // the source because the block was in use.
  [[nodiscard]] std::size_t allocations() const noexcept { return allocations_; }
  [[nodiscard]] std::size_t acquisitions() const noexcept { return acquisitions_; }
  [[nodiscard]] std::size_t fallbacks() const noexcept { return fallbacks_; }

private:
  [[no_unique_address]] Source source_;
  void* block_ = nullptr;
  std::size_t size_ = 0;
  std::size_t align_ = 0;
  bool in_use_ = false;
  std::size_t allocations_ = 0;
  std::size_t acquisitions_ = 0;
  std::size_t fallbacks_ = 0;
};

static_assert(allocator<single_instance_pool<>>);

// A single-instance pool over `A`: a stateless A held as itself, a stateful one by
// reference (it must outlive the pool). Construct it from the allocator: `pool p(a);`.
template <allocation_source A>
using single_instance_over =
    single_instance_pool<std::conditional_t<is_stateless<A>, A, allocator_ref<A>>>;

} // namespace vtr::alloc
