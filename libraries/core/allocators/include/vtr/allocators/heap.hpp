// Independent heaps (decision 0014). `heap` is the runtime interface for code that needs
// variable-size allocation from a caller-chosen heap; there is no process-wide heap.
// `free_list_heap` is an implementation over one region of the program's own, for one thread
// or core: address-ordered first fit with immediate coalescing, so a call walks the free
// blocks. It is an allocator of the family too (allocator.hpp), so containers take it
// through allocator_ref or global (first_of.hpp). When its region has no room, allocate ends
// the program ("out of memory: free-list heap"); try_allocate is for who has another heap to
// ask then.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::alloc {

struct heap_stats {
  std::size_t capacity = 0;
  std::size_t used = 0; // including block headers
  std::size_t high_water = 0;
  std::size_t allocations = 0;
  std::size_t failures = 0; // try_allocate calls that found no room
};

class heap {
public:
  // Never nullptr: a heap without the room ends the program.
  virtual void* allocate(std::size_t n, std::size_t align) noexcept = 0;
  virtual void deallocate(void* p) noexcept = 0;
  [[nodiscard]] virtual heap_stats stats() const noexcept = 0;

protected:
  ~heap() = default;
};

class free_list_heap final : public heap {
public:
  static constexpr std::size_t granule = 16;

  explicit free_list_heap(std::span<std::byte> region) noexcept {
    auto base = align_up(reinterpret_cast<std::uintptr_t>(region.data()), granule);
    auto end = (reinterpret_cast<std::uintptr_t>(region.data()) + region.size()) & ~(granule - 1);
    VTR_ASSERT(end > base + 2 * sizeof(block));
    begin_ = reinterpret_cast<std::byte*>(base);
    end_ = reinterpret_cast<std::byte*>(end);
    free_ = reinterpret_cast<block*>(begin_);
    free_->size = static_cast<std::size_t>(end_ - begin_);
    free_->next = nullptr;
    free_->tag = free_tag;
    stats_.capacity = free_->size;
  }

  void* allocate(std::size_t n, std::size_t align = natural) noexcept override {
    void* const data = try_allocate(n, align);
    if (data == nullptr) [[unlikely]]
      out_of_memory("free-list heap", n);
    return data;
  }
  // The same, but nullptr when the region has no such block (counted in failures).
  void* try_allocate(std::size_t bytes, std::size_t align = natural) noexcept {
    VTR_ASSERT(valid_alignment(align));
    if (bytes > max_request || align > max_request) {
      ++stats_.failures;
      return nullptr;
    }
    const std::size_t boundary = resolve_alignment(bytes, align);
    const std::size_t need = align_up((bytes == 0 ? 1 : bytes) + header, granule);
    block** link = &free_;
    for (block* b = free_; b; link = &b->next, b = b->next) {
      const std::size_t gap = gap_before(b, boundary);
      if (b->size < need || b->size - need < gap)
        continue;
      if (gap) {
        // What lies before the boundary stays free.
        auto* aligned = reinterpret_cast<block*>(reinterpret_cast<std::byte*>(b) + gap);
        aligned->size = b->size - gap;
        aligned->next = b->next;
        b->size = gap;
        b->next = aligned;
        link = &b->next;
        b = aligned;
      }
      if (b->size - need >= min_block) {
        auto* rest = reinterpret_cast<block*>(reinterpret_cast<std::byte*>(b) + need);
        rest->size = b->size - need;
        rest->next = b->next;
        rest->tag = free_tag;
        *link = rest;
        b->size = need;
      } else {
        *link = b->next;
      }
      b->tag = used_tag;
      stats_.used += b->size;
      ++stats_.allocations;
      if (stats_.used > stats_.high_water)
        stats_.high_water = stats_.used;
      return reinterpret_cast<std::byte*>(b) + header;
    }
    ++stats_.failures;
    return nullptr;
  }

  void deallocate(void* p) noexcept override {
    if (!p)
      return;
    auto* b = reinterpret_cast<block*>(static_cast<std::byte*>(p) - header);
    VTR_ASSERT(reinterpret_cast<std::byte*>(b) >= begin_ && reinterpret_cast<std::byte*>(b) < end_);
    if (b->tag != used_tag)
      vtr::panic("free_list_heap: invalid or double free");
    b->tag = free_tag;
    stats_.used -= b->size;
    // Insert in address order and coalesce with neighbours.
    block* prev = nullptr;
    block* cur = free_;
    while (cur && cur < b) {
      prev = cur;
      cur = cur->next;
    }
    b->next = cur;
    if (prev)
      prev->next = b;
    else
      free_ = b;
    if (cur && reinterpret_cast<std::byte*>(b) + b->size == reinterpret_cast<std::byte*>(cur)) {
      b->size += cur->size;
      b->next = cur->next;
    }
    if (prev &&
        reinterpret_cast<std::byte*>(prev) + prev->size == reinterpret_cast<std::byte*>(b)) {
      prev->size += b->size;
      prev->next = b->next;
    }
  }

  // The allocator family's form. The block knows its size, so the two numbers are not read.
  void deallocate(void* data, std::size_t /*bytes*/, std::size_t /*align*/ = natural) noexcept {
    deallocate(data);
  }

  // Whether `data` lies in this heap's region, as each block of its own does.
  [[nodiscard]] bool owns(const void* data) const noexcept {
    const auto at = reinterpret_cast<std::uintptr_t>(data);
    return at >= reinterpret_cast<std::uintptr_t>(begin_) &&
           at < reinterpret_cast<std::uintptr_t>(end_);
  }

  [[nodiscard]] heap_stats stats() const noexcept override { return stats_; }

private:
  struct block {
    std::size_t size; // including header
    block* next;      // free blocks only
    std::uint64_t tag;
  };
  // How many bytes of `b` stay free so that a block after them lies on `boundary`: none, or
  // enough for a block.
  static std::size_t gap_before(const block* b, std::size_t boundary) noexcept {
    const auto first = reinterpret_cast<std::uintptr_t>(b) + header;
    const std::size_t gap = align_up(first, boundary) - first;
    return gap == 0 || gap >= min_block ? gap : gap + align_up(min_block - gap, boundary);
  }
  static constexpr std::size_t header = align_up(sizeof(block), granule);
  static constexpr std::size_t min_block = header + granule;
  static constexpr std::uint64_t free_tag = 0xf4eef4eef4eef4eeull;
  static constexpr std::uint64_t used_tag = 0x05ed05ed05ed05edull;

  std::byte* begin_ = nullptr;
  std::byte* end_ = nullptr;
  block* free_ = nullptr;
  heap_stats stats_{};
};

} // namespace vtr::alloc
