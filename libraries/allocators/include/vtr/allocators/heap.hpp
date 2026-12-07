// Independent heaps (decision 0014). `heap` is the runtime interface for code that needs
// variable-size allocation from a caller-chosen heap; there is no process-wide heap.
// `free_list_heap` is the first implementation: address-ordered first fit with immediate
// coalescing over one region. Adequate for coroutine frames and control objects in M1; a
// size-class/TLSF heap with per-core caches is phase 7.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/allocators/provider.hpp>

namespace vtr::alloc {

struct heap_stats {
  std::size_t capacity = 0;
  std::size_t used = 0; // including block headers
  std::size_t high_water = 0;
  std::size_t allocations = 0;
  std::size_t failures = 0;
};

class heap {
public:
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

  void* allocate(std::size_t n, std::size_t align) noexcept override {
    if (n == 0)
      n = 1;
    if (!is_pow2(align) || align > granule) {
      ++stats_.failures;
      return nullptr; // larger alignments come from a provider, not the heap
    }
    std::size_t need = align_up(n + header, granule);
    block** link = &free_;
    for (block* b = free_; b; link = &b->next, b = b->next) {
      if (b->size < need)
        continue;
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

  [[nodiscard]] heap_stats stats() const noexcept override { return stats_; }

private:
  struct block {
    std::size_t size; // including header
    block* next;      // free blocks only
    std::uint64_t tag;
  };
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
