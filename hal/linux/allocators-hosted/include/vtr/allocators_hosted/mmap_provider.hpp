// Hosted memory provider: anonymous private mappings (Linux). Separate target so portable
// consumers never link OS code (decision 0009). Both types here are paging_providers
// (<vtr/allocators/paging.hpp>, which has the contract of page_sizes, allocate_huge and
// decommit):
//   mmap_provider     huge pages are transparent ones: aligned memory with MADV_HUGEPAGE.
//   hugetlb_provider  huge pages come from the kernel's reserved pool (MAP_HUGETLB) first.
#pragma once

#include <atomic>
#include <cstddef>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/provider.hpp>

namespace vtr::alloc {

// Maps and unmaps each allocation. Any thread may call it, as two heaps over one do.
class mmap_provider {
public:
  std::expected<std::span<std::byte>, alloc_error> allocate(std::size_t n,
                                                            std::size_t align) noexcept;
  void deallocate(std::span<std::byte> s, std::size_t align) noexcept;
  [[nodiscard]] std::size_t page_size() const noexcept;
  [[nodiscard]] std::size_t mapped_bytes() const noexcept {
    return mapped_.load(std::memory_order_relaxed);
  }

  // The base page, and the transparent huge page's size unless the system has them off
  // (/sys/kernel/mm/transparent_hugepage/enabled is "never", or is not there). The first call
  // of this or of allocate_huge reads /sys, and the provider keeps the answer.
  [[nodiscard]] page_size_set page_sizes() const noexcept;
  // A run the kernel is asked to back with transparent huge pages when `page` is at least
  // their size; it may still use base pages (/proc/self/smaps, AnonHugePages, shows which).
  std::expected<backed_run, alloc_error> allocate_huge(std::size_t bytes, std::size_t align,
                                                       std::size_t page) noexcept;
  // MADV_DONTNEED: the pages go back now and read as zeros once touched again. False when
  // the kernel refuses (locked memory, part of a reserved huge page).
  bool decommit(std::span<std::byte> span) noexcept;

protected:
  std::atomic<std::size_t> mapped_ = 0; // bytes mapped and not yet unmapped; a count alone

private:
  [[nodiscard]] std::size_t transparent_page() const noexcept;
  static constexpr std::size_t unread = 1;
  // The transparent huge page's size, 0 for none. Two threads may both read it: the same.
  mutable std::atomic<std::size_t> transparent_ = unread;
};

// An mmap_provider whose huge requests take reserved huge pages (2 MiB or 1 GiB, set aside
// by the administrator in /proc/sys/vm/nr_hugepages or on the kernel's command line),
// falling back to a smaller reserved size, then to what mmap_provider does. A run is granted
// whole or not at all: the kernel reserves its pages when it is mapped.
class hugetlb_provider : public mmap_provider {
public:
  // mmap_provider's sizes, and each reserved size with a page to spare now: reads the pools'
  // counts in /sys at each call.
  [[nodiscard]] page_size_set page_sizes() const noexcept;
  std::expected<backed_run, alloc_error> allocate_huge(std::size_t bytes, std::size_t align,
                                                       std::size_t page) noexcept;
};

static_assert(paging_provider<mmap_provider>);
static_assert(paging_provider<hugetlb_provider>);

} // namespace vtr::alloc
