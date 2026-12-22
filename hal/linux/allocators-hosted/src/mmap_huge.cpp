// The paging_provider members of mmap_provider and hugetlb_provider: what /sys says of huge
// pages, madvise, and reserved huge pages. A file of its own, so a program that only maps
// and unmaps links none of it.
#include <vtr/allocators_hosted/mmap_provider.hpp>

#include <bit>
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>

namespace vtr::alloc {
namespace {

constexpr std::size_t largest = std::size_t{1} << 45; // past it, refused before mapping

// The start of a /sys file, or nothing when it cannot be read.
struct sys_file {
  char text[128];
  std::size_t size = 0;

  explicit sys_file(const char* path) noexcept {
    const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
      return;
    if (const ssize_t got = ::read(fd, text, sizeof text); got > 0)
      size = static_cast<std::size_t>(got);
    ::close(fd);
  }
  [[nodiscard]] std::string_view view() const noexcept { return {text, size}; }
  // The decimal number the file starts with, or 0.
  [[nodiscard]] std::size_t number() const noexcept {
    std::size_t value = 0;
    for (const char c : view()) {
      if (c < '0' || c > '9')
        break;
      value = value * 10 + static_cast<std::size_t>(c - '0');
    }
    return value;
  }
};

// The transparent huge page's size, or 0 when the system has none.
std::size_t read_transparent_page() noexcept {
  const sys_file enabled("/sys/kernel/mm/transparent_hugepage/enabled");
  if (enabled.size == 0 || enabled.view().contains("[never]"))
    return 0;
  const std::size_t size = sys_file("/sys/kernel/mm/transparent_hugepage/hpage_pmd_size").number();
  return is_pow2(size) ? size : 0;
}

std::size_t pool_count(std::size_t page, const char* what) noexcept {
  char path[96];
  std::snprintf(path, sizeof path, "/sys/kernel/mm/hugepages/hugepages-%zukB/%s", page >> 10, what);
  return sys_file(path).number();
}

// Whether the pool of `page`-sized pages has one no mapping has reserved, or may grow by
// one.
bool pool_has_page(std::size_t page) noexcept {
  return pool_count(page, "free_hugepages") > pool_count(page, "resv_hugepages") ||
         pool_count(page, "nr_overcommit_hugepages") > pool_count(page, "surplus_hugepages");
}

// `bytes` (a multiple of `page`) of reserved `page`-sized pages aligned to `align`, or
// nullptr. Without MAP_NORESERVE the kernel sets the pages aside here, so a pool that is
// short refuses the mapping instead of killing the program at a later touch. An alignment
// above the page over-maps and trims, which needs the extra pages for that moment.
std::byte* map_reserved(std::size_t bytes, std::size_t align, std::size_t page) noexcept {
  if (bytes > largest || align > largest)
    return nullptr;
  const std::size_t total = bytes + (align > page ? align - page : 0);
  const int size_flag = std::countr_zero(page) << MAP_HUGE_SHIFT;
  void* p = ::mmap(nullptr, total, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB | size_flag, -1, 0);
  if (p == MAP_FAILED)
    return nullptr;
  const auto base = reinterpret_cast<std::uintptr_t>(p);
  const std::uintptr_t start = align_up(base, align);
  if (start > base)
    ::munmap(p, start - base);
  if (const std::size_t tail = (base + total) - (start + bytes))
    ::munmap(reinterpret_cast<void*>(start + bytes), tail);
  return reinterpret_cast<std::byte*>(start);
}

} // namespace

std::size_t mmap_provider::transparent_page() const noexcept {
  if (transparent_ == unread)
    transparent_ = read_transparent_page();
  return transparent_;
}

page_size_set mmap_provider::page_sizes() const noexcept {
  page_size_set sizes{page_size()};
  if (const std::size_t huge = transparent_page())
    sizes.add(huge);
  return sizes;
}

std::expected<backed_run, alloc_error>
mmap_provider::allocate_huge(std::size_t bytes, std::size_t align, std::size_t page) noexcept {
  const std::size_t base = page_size();
  if (const auto refused = huge_request_error(bytes, align, page, base))
    return std::unexpected(*refused);
  const auto run = allocate(bytes, align > page ? align : page);
  if (!run)
    return std::unexpected(run.error());
  const std::size_t huge = transparent_page();
  if (huge != 0 && huge <= page && ::madvise(run->data(), bytes, MADV_HUGEPAGE) == 0)
    return backed_run{*run, huge};
  return backed_run{*run, base};
}

bool mmap_provider::decommit(std::span<std::byte> span) noexcept {
  VTR_ASSERT(whole_pages(span, page_size()));
  return ::madvise(span.data(), span.size(), MADV_DONTNEED) == 0;
}

page_size_set hugetlb_provider::page_sizes() const noexcept {
  page_size_set sizes = mmap_provider::page_sizes();
  for (const std::size_t size : {huge_page_2m, huge_page_1g})
    if (pool_has_page(size))
      sizes.add(size);
  return sizes;
}

std::expected<backed_run, alloc_error>
hugetlb_provider::allocate_huge(std::size_t bytes, std::size_t align, std::size_t page) noexcept {
  if (const auto refused = huge_request_error(bytes, align, page, page_size()))
    return std::unexpected(*refused);
  const std::size_t aligned_to = align > page ? align : page;
  for (const std::size_t size : {huge_page_1g, huge_page_2m}) {
    if (size > page)
      continue;
    if (std::byte* p = map_reserved(bytes, aligned_to, size)) {
      mapped_ += bytes;
      return backed_run{{p, bytes}, size};
    }
  }
  return mmap_provider::allocate_huge(bytes, align, page);
}

} // namespace vtr::alloc
