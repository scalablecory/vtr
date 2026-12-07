#include <vtr/allocators_hosted/mmap_provider.hpp>

#include <sys/mman.h>
#include <unistd.h>

namespace vtr::alloc {

std::size_t mmap_provider::page_size() const noexcept {
  return static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
}

// Over-maps by `align` and trims, so any power-of-two alignment works.
std::expected<std::span<std::byte>, alloc_error>
mmap_provider::allocate(std::size_t n, std::size_t align) noexcept {
  if (n == 0)
    return std::unexpected(alloc_error::bad_size);
  if (!is_pow2(align))
    return std::unexpected(alloc_error::bad_alignment);
  const std::size_t page = page_size();
  if (align < page)
    align = page;
  const std::size_t len = align_up(n, page);
  if (len > (std::size_t{1} << 45))
    return std::unexpected(alloc_error::out_of_memory);
  const std::size_t total = len + align;
  void* p = ::mmap(nullptr, total, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (p == MAP_FAILED)
    return std::unexpected(alloc_error::out_of_memory);
  auto base = reinterpret_cast<std::uintptr_t>(p);
  auto start = align_up(base, align);
  if (start > base)
    ::munmap(p, start - base);
  std::size_t tail = (base + total) - (start + len);
  if (tail)
    ::munmap(reinterpret_cast<void*>(start + len), tail);
  mapped_ += len;
  return std::span<std::byte>(reinterpret_cast<std::byte*>(start), n);
}

void mmap_provider::deallocate(std::span<std::byte> s, std::size_t) noexcept {
  const std::size_t len = align_up(s.size(), page_size());
  ::munmap(s.data(), len);
  mapped_ -= len;
}

} // namespace vtr::alloc
