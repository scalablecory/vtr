// The hosted system page source (src/system_chunks.cpp, decision 0113 item 5): chunks
// aligned to their size, a chunk given back stays readable and is taken again first,
// larger runs are unmapped, and the system page heap over it grows and gives back.
#include <vtr/allocators/pages.hpp>
#include <vtr/testing/testing.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

using namespace vtr::alloc;

namespace {

constexpr std::size_t chunk = VTR_ALLOC_PAGE_CHUNK_BYTES;

bool aligned(const void* p, std::size_t a) { return reinterpret_cast<std::uintptr_t>(p) % a == 0; }

// Whether the page at `p` is mapped (mincore fails with ENOMEM on an unmapped range).
bool mapped(const void* p) {
  unsigned char resident = 0;
  return ::mincore(const_cast<void*>(p), page_bytes, &resident) == 0;
}

} // namespace

TEST_CASE("hosted pages: a chunk is aligned to its size and taken again first once given") {
  void* a = take_system_chunks(chunk, chunk);
  REQUIRE(a);
  CHECK(aligned(a, chunk));
  std::memset(a, 0x3c, chunk);
  give_system_chunks(a, chunk);
  CHECK(mapped(a)); // still readable: a stale pop may read its first page
  CHECK(mapped(static_cast<std::byte*>(a) + chunk - page_bytes));
  // Released: past the first page, the pages read as zeros again.
  CHECK_EQ(static_cast<unsigned char*>(a)[chunk - 1], 0u);
  void* again = take_system_chunks(chunk, chunk);
  CHECK(again == a);
  give_system_chunks(again, chunk);
}

TEST_CASE("hosted pages: cooled pages have no memory until they are written to again") {
  auto* const a = static_cast<std::byte*>(take_system_chunks(chunk, chunk));
  REQUIRE(a);
  std::memset(a, 0x3c, chunk);
  const auto resident = [&](std::size_t page) {
    unsigned char there = 0;
    return ::mincore(a + page * page_bytes, page_bytes, &there) == 0 && (there & 1) != 0;
  };
  CHECK(resident(4));
  cool_system_pages(a + 4 * page_bytes, 4 * page_bytes);
  CHECK(resident(3));
  for (std::size_t page = 4; page < 8; ++page)
    CHECK(!resident(page));
  CHECK(resident(8));
  a[5 * page_bytes] = std::byte{1};
  CHECK(resident(5));
  CHECK(!resident(6));
  // The kernel refuses for a locked page, and a free says nothing of that.
  REQUIRE(::mlock(a + 9 * page_bytes, page_bytes) == 0);
  errno = ENOENT;
  cool_system_pages(a + 9 * page_bytes, page_bytes);
  CHECK_EQ(errno, ENOENT);
  CHECK(resident(9));
  REQUIRE(::munlock(a + 9 * page_bytes, page_bytes) == 0);
  give_system_chunks(a, chunk);
}

TEST_CASE("hosted pages: a run of several chunks is aligned, and unmapped when given back") {
  void* big = take_system_chunks(4 * chunk, 4 * chunk);
  REQUIRE(big);
  CHECK(aligned(big, 4 * chunk));
  std::memset(big, 0x11, 4 * chunk);
  give_system_chunks(big, 4 * chunk);
  CHECK(!mapped(big));
  CHECK(take_system_chunks(0, chunk) == nullptr);
  CHECK(take_system_chunks(chunk, 3 * chunk) == nullptr);            // not a power of two
  CHECK(take_system_chunks(std::size_t{1} << 50, chunk) == nullptr); // refused unmapped
}

#if VTR_ALLOC_PAGES_FROM_NEW
// Under AddressSanitizer or ThreadSanitizer (VTR_ALLOC_SANITIZERS_TAKE_NEW) the pages are
// ::operator new's, each run its own allocation the sanitizer sees, aligned to a page.
TEST_CASE("hosted pages: under a sanitizer each run is an aligned allocation of its own") {
  void* run = pages::allocate(64 * 1024);
  REQUIRE(run);
  CHECK(aligned(run, page_bytes));
  std::memset(run, 0x77, 64 * 1024);
  pages::deallocate(run, 64 * 1024);
}
#else
TEST_CASE("hosted pages: the system page heap takes chunks as it grows and gives them back") {
  auto& heap = system_page_heap();
  const auto before = heap.stats();
  constexpr std::size_t run = 64 * 1024;
  constexpr std::size_t count = 4 * chunk / run; // four chunks' worth, at least
  void* runs[count];
  for (auto& r : runs) {
    r = pages::allocate(run);
    REQUIRE(r);
    std::memset(r, 0x77, run);
  }
  CHECK(heap.stats().chunks >= before.chunks + 3);
  for (auto* r : runs)
    pages::deallocate(r, run);
  CHECK(heap.stats().given_back > before.given_back);
  CHECK(heap.stats().chunks <= before.chunks + 2); // at most a spare more than before
  void* large = pages::allocate(2 * chunk);        // above half a chunk: mapped for itself
  REQUIRE(large);
  CHECK(aligned(large, 2 * chunk));
  pages::deallocate(large, 2 * chunk);
  CHECK(!mapped(large));
}
#endif
