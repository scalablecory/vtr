// Single-instance pool (decision 0040): one block, reused. The first allocation takes it
// from the source; every later one returns the same pointer, so a coroutine called again
// and again in a loop gets its frame for one compare and one load. deallocate never does
// anything (deallocate_is_noop: a coroutine frame from it carries a one-word trailer and
// its free makes no call); the destructor returns the block, if one was taken.
//
// The block is aligned naturally for its size (alloc::natural), or more where a request
// asked for more. Natural alignment only grows with the size, so every natural request
// that fits the block's size fits its alignment too, and the fast path compares sizes
// only. A request larger than the block, or aligned beyond it, replaces it: the old
// block goes back to the source.
//
// One live allocation at a time: the next allocation reuses the block, so a second one
// while the first is still in use (recursion, two children of a when_all sharing the
// pool, a frame kept past the loop iteration) overlaps it. Nothing detects that: the free
// that would tell the pool the block is no longer in use does nothing, by design.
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
  static constexpr bool deallocate_is_noop = true;
  static constexpr bool can_refuse = vtr::alloc::can_refuse<Source>;

  single_instance_pool() noexcept
    requires std::is_default_constructible_v<Source>
      : source_{} {}
  explicit single_instance_pool(Source source) noexcept : source_(source) {}
  single_instance_pool(const single_instance_pool&) = delete;
  single_instance_pool& operator=(const single_instance_pool&) = delete;
  ~single_instance_pool() {
    if (block_)
      release_to(source_, block_, size_, align_);
  }

  // `natural` is 0, so it passes the alignment test against any block (the block is at
  // least naturally aligned for its size, and so for every size it serves); an explicit
  // power of two passes when the block is aligned to it. n - 1 < size_ is n <= size_ for
  // n > 0, and sends n == 0 (and the empty pool, size_ 0) to the slow path.
  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    if (n - 1 < size_ && align <= align_ && (align & (align - 1)) == 0) [[likely]]
      return block_;
    return replace(n, align);
  }
  template <std::size_t Size, std::size_t Align = natural>
  void* allocate() noexcept {
    static_assert(Size > 0 && valid_alignment(Align));
    if (Size <= size_ && Align <= align_) [[likely]]
      return block_;
    return replace(Size, Align);
  }

  // Never does anything: the block stays for the next allocation.
  void deallocate(void*, std::size_t, std::size_t = natural) noexcept {}
  template <std::size_t Size, std::size_t Align = natural>
  void deallocate(void*) noexcept {}

  [[nodiscard]] std::size_t block_size() const noexcept { return size_; }
  [[nodiscard]] std::size_t block_alignment() const noexcept { return align_; }
  // Blocks taken from the source (1 for a pool used as intended; more when a request
  // outgrew the block).
  [[nodiscard]] std::size_t acquisitions() const noexcept { return acquisitions_; }

private:
  [[gnu::noinline]] void* replace(std::size_t n, std::size_t align) noexcept {
    VTR_ASSERT(n != 0 && valid_alignment(align));
    const std::size_t bytes = n > size_ ? n : size_;
    // Natural for the new size, raised to what this request (or the old block) needed,
    // so the block keeps serving every request it served before.
    std::size_t keep = natural_alignment(bytes);
    const std::size_t asked = resolve_alignment(n, align);
    keep = asked > keep ? asked : keep;
    keep = align_ > keep ? align_ : keep;
    void* fresh = source_.allocate(bytes, keep);
    if constexpr (can_refuse)
      if (!fresh)
        return nullptr; // the old block, if any, stays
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
  std::size_t align_ = 0; // at least natural_alignment(size_) once there is one
  std::size_t acquisitions_ = 0;
};

static_assert(allocator<single_instance_pool<>>);

// A single-instance pool over `A`: a stateless A held as itself, a stateful one by
// reference (it must outlive the pool). Construct it from the allocator: `pool p(a);`.
template <allocation_source A>
using single_instance_over =
    single_instance_pool<std::conditional_t<is_stateless<A>, A, allocator_ref<A>>>;

} // namespace vtr::alloc
