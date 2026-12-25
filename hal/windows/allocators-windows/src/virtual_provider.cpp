#include "aligned_region.hpp"

#include <vtr/allocators_windows/virtual_provider.hpp>

namespace vtr::alloc {
namespace {

// Releases the reservation that begins at `base` once none of its pages is committed.
// Windows keeps no size for it, but the pages past its end belong to another one.
void release_if_empty(void* base) noexcept {
  MEMORY_BASIC_INFORMATION first{}, next{};
  VTR_ASSERT(::VirtualQuery(base, &first, sizeof first) != 0);
  if (first.State != MEM_RESERVE)
    return;
  void* end = static_cast<std::byte*>(base) + first.RegionSize;
  if (::VirtualQuery(end, &next, sizeof next) != 0 && next.State != MEM_FREE &&
      next.AllocationBase == base)
    return; // a later piece is still in use
  VTR_ASSERT(::VirtualFree(base, 0, MEM_RELEASE) != 0);
}

} // namespace

std::size_t virtual_provider::page_size() const noexcept {
  SYSTEM_INFO info;
  ::GetSystemInfo(&info);
  return info.dwPageSize;
}

std::expected<std::span<std::byte>, alloc_error>
virtual_provider::allocate(std::size_t n, std::size_t align) noexcept {
  if (n == 0)
    return std::unexpected(alloc_error::bad_size);
  if (!is_pow2(align))
    return std::unexpected(alloc_error::bad_alignment);
  if (n > windows_detail::largest)
    return std::unexpected(alloc_error::out_of_memory);
  const std::size_t len = align_up(n, page_size());
  void* p = windows_detail::commit_aligned(len, align);
  if (!p)
    return std::unexpected(alloc_error::out_of_memory);
  mapped_ += len;
  return std::span<std::byte>(static_cast<std::byte*>(p), n);
}

void virtual_provider::deallocate(std::span<std::byte> s, std::size_t) noexcept {
  const std::size_t page = page_size();
  const std::size_t len = align_up(s.size(), page);
  MEMORY_BASIC_INFORMATION info{};
  VTR_ASSERT(reinterpret_cast<std::uintptr_t>(s.data()) % page == 0 &&
             ::VirtualQuery(s.data(), &info, sizeof info) != 0 && info.State == MEM_COMMIT &&
             info.RegionSize >= len);
  VTR_ASSERT(::VirtualFree(s.data(), len, MEM_DECOMMIT) != 0);
  mapped_ -= len;
  release_if_empty(info.AllocationBase);
}

page_size_set virtual_provider::page_sizes() const noexcept { return {page_size()}; }

std::expected<backed_run, alloc_error>
virtual_provider::allocate_huge(std::size_t bytes, std::size_t align, std::size_t page) noexcept {
  const std::size_t smallest = page_size();
  if (const auto refused = huge_request_error(bytes, align, page, smallest))
    return std::unexpected(*refused);
  const auto run = allocate(bytes, align > page ? align : page);
  if (!run)
    return std::unexpected(run.error());
  return backed_run{*run, smallest};
}

bool virtual_provider::decommit(std::span<std::byte> span) noexcept {
  VTR_ASSERT(whole_pages(span, page_size()));
  return ::DiscardVirtualMemory(span.data(), span.size()) == ERROR_SUCCESS;
}

} // namespace vtr::alloc
