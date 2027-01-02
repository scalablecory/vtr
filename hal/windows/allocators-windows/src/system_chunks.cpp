// The system page source of a Windows program (decision 0113 item 5; declared in
// <vtr/allocators/pages.hpp>), the counterpart of allocators-hosted's: chunks of committed
// memory aligned to their size. A chunk given back is decommitted past its first page, so
// its memory and its commit charge go back to the system, but its addresses stay reserved
// on a reuse list threaded through that first page, because a pop that read a stale head
// may still read its side table (chunk_heap.hpp, give-back). A take of one chunk reuses the
// most recent first and commits it again, which the system may refuse: the chunk then
// stays on the list for a later take. Larger runs are released whole. Called only by the
// system page heap, under its lock.
#include "aligned_region.hpp"

#include <cstring>
#include <vtr/allocators/pages.hpp>

namespace vtr::alloc {
namespace {

constexpr std::size_t chunk = VTR_ALLOC_PAGE_CHUNK_BYTES;

void* reuse = nullptr; // the chunk given back last; its first bytes hold the next one

} // namespace

void* take_system_chunks(std::size_t bytes, std::size_t align) noexcept {
  if (bytes == 0 || !is_pow2(align) || bytes > windows_detail::largest)
    return nullptr;
  if (bytes == chunk && align <= chunk && reuse) {
    void* p = reuse;
    if (!::VirtualAlloc(static_cast<std::byte*>(p) + page_bytes, chunk - page_bytes, MEM_COMMIT,
                        PAGE_READWRITE))
      return nullptr;
    std::memcpy(&reuse, p, sizeof reuse);
    return p;
  }
  return windows_detail::commit_aligned(align_up(bytes, page_bytes), align);
}

void give_system_chunks(void* p, std::size_t bytes) noexcept {
  if (bytes != chunk) {
    VTR_ASSERT(::VirtualFree(p, 0, MEM_RELEASE) != 0);
    return;
  }
  // The first page stays: it holds the side table a stale pop may read, and the link.
  VTR_ASSERT(::VirtualFree(static_cast<std::byte*>(p) + page_bytes, chunk - page_bytes,
                           MEM_DECOMMIT) != 0);
  std::memcpy(p, &reuse, sizeof reuse);
  reuse = p;
}

// The pages lose their memory and stay committed: their commit charge isn't given back, so a later
// use of them can't be refused and needs no call. MEM_RESET says that what they hold is not worth
// keeping, and an unlock of pages that nobody locked takes them from the process, which it calls a
// failure. DiscardVirtualMemory does both in one call that takes 45 times as long. A free may be
// between a call of the program's and its look at the last error.
void cool_system_pages(void* pages, std::size_t bytes) noexcept {
  const DWORD kept = ::GetLastError();
  VTR_ASSERT(::VirtualAlloc(pages, bytes, MEM_RESET, PAGE_READWRITE) != nullptr);
  (void)::VirtualUnlock(pages, bytes);
  ::SetLastError(kept);
}

} // namespace vtr::alloc
