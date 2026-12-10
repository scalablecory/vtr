// Single-instance pool (decision 0040): one block, reused. The first allocation takes it
// from the source; every later one returns the same pointer, so a coroutine called again
// and again in a loop gets its frame for one compare and one load. deallocate does
// nothing (deallocate_is_noop: a coroutine frame from it carries a one-word trailer and
// its free makes no call); the destructor returns the block to the source.
//
// The block is taken aligned to at least 64 (alloc::max_natural_alignment), so every
// request of the natural alignment fits it once the size does. A request larger than the
// block, or aligned beyond it, replaces it: the old block goes back to the source.
//
// One live allocation at a time: the next allocation reuses the block, so a second one
// while the first is still in use (recursion, two children of a when_all sharing the
// pool, a frame kept past the loop iteration) overlaps it. That is the price of a free
// that does nothing; with VTR_DEBUG_CHECKS defined the pool tracks its block and panics
// on such an allocation (deallocate then clears the mark, and is not a no-op).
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
#include <vtr/core/panic.hpp>

namespace vtr::alloc {

template <allocation_source Source = default_pool>
class single_instance_pool {
public:
#ifdef VTR_DEBUG_CHECKS
  static constexpr bool deallocate_is_noop = false;
#else
  static constexpr bool deallocate_is_noop = true;
#endif

  single_instance_pool() noexcept
    requires std::is_default_constructible_v<Source>
      : source_{} {}
  explicit single_instance_pool(Source source) noexcept : source_(source) {}
  single_instance_pool(const single_instance_pool&) = delete;
  single_instance_pool& operator=(const single_instance_pool&) = delete;
  ~single_instance_pool() {
#ifdef VTR_DEBUG_CHECKS
    VTR_ASSERT(!in_use_); // the block's user must end first
#endif
    if (block_)
      release_to(source_, block_, size_, align_);
  }

  // `natural` is 0, so it passes the alignment test against any block; an explicit
  // power of two passes when the block is aligned to it. n - 1 < size_ is n <= size_ for
  // n > 0, and sends n == 0 (and the empty pool, size_ 0) to the slow path.
  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    if (n - 1 < size_ && align <= align_ && (align & (align - 1)) == 0) [[likely]] {
      mark_in_use();
      return block_;
    }
    return replace(n, align);
  }
  template <std::size_t Size, std::size_t Align = natural>
  void* allocate() noexcept {
    static_assert(Size > 0 && valid_alignment(Align));
    if (Size <= size_ && Align <= align_) [[likely]] {
      mark_in_use();
      return block_;
    }
    return replace(Size, Align);
  }

  void deallocate([[maybe_unused]] void* p, std::size_t, std::size_t = natural) noexcept {
#ifdef VTR_DEBUG_CHECKS
    if (p) {
      VTR_ASSERT(p == block_ && in_use_); // only the block is ever handed out
      in_use_ = false;
    }
#endif
  }
  template <std::size_t Size, std::size_t Align = natural>
  void deallocate(void* p) noexcept {
    deallocate(p, Size, Align);
  }

  [[nodiscard]] std::size_t block_size() const noexcept { return size_; }
  [[nodiscard]] std::size_t block_alignment() const noexcept { return align_; }
  // Blocks taken from the source (1 for a pool used as intended; more when a request
  // outgrew the block).
  [[nodiscard]] std::size_t acquisitions() const noexcept { return acquisitions_; }

private:
  void mark_in_use() noexcept {
#ifdef VTR_DEBUG_CHECKS
    VTR_ASSERT(!in_use_); // a second live allocation would overlap the first
    in_use_ = true;
#endif
  }
  [[gnu::noinline]] void* replace(std::size_t n, std::size_t align) noexcept {
    if (n == 0 || !valid_alignment(align))
      return nullptr;
    const std::size_t a = resolve_alignment(n, align);
    // Aligned to at least 64, and to the larger of the old and new alignments, so every
    // natural request (and the old one) fits the new block once its size does.
    std::size_t keep = a > align_ ? a : align_;
    keep = keep < max_natural_alignment ? max_natural_alignment : keep;
    const std::size_t bytes = n > size_ ? n : size_;
    mark_in_use();
    void* fresh = source_.allocate(bytes, keep);
    if (!fresh) {
#ifdef VTR_DEBUG_CHECKS
      in_use_ = false;
#endif
      return nullptr; // the old block, if any, stays
    }
    if (block_)
      release_to(source_, block_, size_, align_);
    block_ = fresh;
    size_ = bytes;
    align_ = keep;
    ++acquisitions_;
    return block_;
  }

  [[no_unique_address]] Source source_;
  void* block_ = nullptr;
  std::size_t size_ = 0;  // 0 while there is no block
  std::size_t align_ = 0; // at least 64 once there is one
  std::size_t acquisitions_ = 0;
#ifdef VTR_DEBUG_CHECKS
  bool in_use_ = false;
#endif
};

static_assert(allocator<single_instance_pool<>>);

// A single-instance pool over `A`: a stateless A held as itself, a stateful one by
// reference (it must outlive the pool). Construct it from the allocator: `pool p(a);`.
template <allocation_source A>
using single_instance_over =
    single_instance_pool<std::conditional_t<is_stateless<A>, A, allocator_ref<A>>>;

} // namespace vtr::alloc
