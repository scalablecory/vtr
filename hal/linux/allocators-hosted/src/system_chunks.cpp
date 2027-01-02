// The system page source of a hosted program (decision 0113 item 5; declared in
// <vtr/allocators/pages.hpp>): chunks mapped anonymously, aligned by over-mapping and
// trimming. A chunk given back is released to the kernel (MADV_DONTNEED: its pages read
// as zeros until touched) but stays mapped, on a reuse list threaded through its first
// bytes, because a pop that read a stale head may still read its side table
// (chunk_heap.hpp, give-back); a take of one chunk reuses the most recent first. Larger
// runs are unmapped. Called only by the system page heap, under its lock.
#include <vtr/allocators/pages.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <sys/mman.h>

namespace vtr::alloc {
namespace {

constexpr std::size_t chunk = VTR_ALLOC_PAGE_CHUNK_BYTES;
constexpr std::size_t largest = std::size_t{1} << 45; // past it, refused before mapping

void* reuse = nullptr; // the chunk given back last; its first bytes hold the next one

} // namespace

void* take_system_chunks(std::size_t bytes, std::size_t align) noexcept {
  if (bytes == 0 || !is_pow2(align) || bytes > largest || align > largest)
    return nullptr;
  if (bytes == chunk && align <= chunk && reuse) {
    void* p = reuse;
    std::memcpy(&reuse, p, sizeof reuse);
    return p;
  }
  if (align < page_bytes)
    align = page_bytes;
  const std::size_t len = align_up(bytes, page_bytes);
  const std::size_t total = len + align;
  void* p = ::mmap(nullptr, total, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (p == MAP_FAILED)
    return nullptr;
  const auto base = reinterpret_cast<std::uintptr_t>(p);
  const std::uintptr_t start = align_up(base, align);
  if (start > base)
    ::munmap(p, start - base);
  if (const std::size_t tail = (base + total) - (start + len))
    ::munmap(reinterpret_cast<void*>(start + len), tail);
  return reinterpret_cast<void*>(start);
}

void give_system_chunks(void* p, std::size_t bytes) noexcept {
  if (bytes != chunk) {
    ::munmap(p, align_up(bytes, page_bytes));
    return;
  }
  // The first page stays: it holds the side table a stale pop may read, and the link.
  ::madvise(static_cast<std::byte*>(p) + page_bytes, chunk - page_bytes, MADV_DONTNEED);
  std::memcpy(p, &reuse, sizeof reuse);
  reuse = p;
}

// The next write to such a page gives it memory again, a page fault each. Locked pages refuse and
// keep theirs. A free may be between a call of the program's and its look at errno.
void cool_system_pages(void* pages, std::size_t bytes) noexcept {
  const int kept = errno;
  ::madvise(pages, bytes, MADV_DONTNEED);
  errno = kept;
}

} // namespace vtr::alloc
