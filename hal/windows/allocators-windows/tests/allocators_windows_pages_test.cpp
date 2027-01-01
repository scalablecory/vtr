// The Windows system page source (src/system_chunks.cpp, decision 0113 item 5): chunks
// aligned to their size; a chunk given back keeps its first page readable, gives the rest
// back to the system and is taken again first; larger runs are released; and the system
// page heap over it grows and gives back.
#include <vtr/allocators/pages.hpp>
#include <vtr/testing/testing.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <Psapi.h>

#include <cstdint>
#include <cstring>

using namespace vtr::alloc;

namespace {

constexpr std::size_t chunk = VTR_ALLOC_PAGE_CHUNK_BYTES;

bool aligned(const void* p, std::size_t a) { return reinterpret_cast<std::uintptr_t>(p) % a == 0; }

// What the system holds at `p`: MEM_COMMIT, MEM_RESERVE or MEM_FREE.
DWORD state_of(const void* p) {
  MEMORY_BASIC_INFORMATION info{};
  return ::VirtualQuery(p, &info, sizeof info) ? info.State : 0;
}

} // namespace

TEST_CASE("windows pages: a chunk is aligned to its size and taken again first once given") {
  void* a = take_system_chunks(chunk, chunk);
  REQUIRE(a);
  CHECK(aligned(a, chunk));
  std::memset(a, 0x3c, chunk);
  auto* bytes = static_cast<unsigned char*>(a);
  give_system_chunks(a, chunk);
  CHECK(state_of(a) == MEM_COMMIT); // a stale pop may read its first page
  CHECK(state_of(bytes + page_bytes) == MEM_RESERVE);
  CHECK(state_of(bytes + chunk - 1) == MEM_RESERVE);
  void* again = take_system_chunks(chunk, chunk);
  REQUIRE(again == a);
  CHECK_EQ(bytes[page_bytes], 0u); // committed again, as zeros
  CHECK_EQ(bytes[chunk - 1], 0u);
  give_system_chunks(again, chunk);
}

TEST_CASE("windows pages: the reuse list is last in, first out") {
  void* a = take_system_chunks(chunk, chunk);
  void* b = take_system_chunks(chunk, chunk);
  REQUIRE(a && b);
  give_system_chunks(a, chunk);
  give_system_chunks(b, chunk);
  CHECK(take_system_chunks(chunk, chunk) == b);
  CHECK(take_system_chunks(chunk, chunk) == a);
  give_system_chunks(a, chunk);
  give_system_chunks(b, chunk);
}

TEST_CASE("windows pages: cooled pages leave memory, stay committed, and can be written again") {
  auto* const a = static_cast<std::byte*>(take_system_chunks(chunk, chunk));
  REQUIRE(a);
  std::memset(a, 0x3c, chunk);
  const auto resident = [&](std::size_t page) {
    PSAPI_WORKING_SET_EX_INFORMATION one{};
    one.VirtualAddress = a + page * page_bytes;
    REQUIRE(::K32QueryWorkingSetEx(::GetCurrentProcess(), &one, sizeof one));
    return one.VirtualAttributes.Valid != 0;
  };
  CHECK(resident(4));
  ::SetLastError(ERROR_FILE_NOT_FOUND);
  cool_system_pages(a + 4 * page_bytes, 4 * page_bytes);
  CHECK_EQ(::GetLastError(), DWORD{ERROR_FILE_NOT_FOUND}); // a free says nothing of it
  CHECK(resident(3));
  for (std::size_t page = 4; page < 8; ++page)
    CHECK(!resident(page));
  CHECK(resident(8));
  CHECK(state_of(a + 4 * page_bytes) == MEM_COMMIT); // nothing that could be refused comes next
  a[5 * page_bytes] = std::byte{1};
  CHECK(resident(5));
  CHECK(!resident(6));
  give_system_chunks(a, chunk);
}

TEST_CASE("windows pages: a run of several chunks is aligned, and released when given back") {
  void* big = take_system_chunks(4 * chunk, 4 * chunk);
  REQUIRE(big);
  CHECK(aligned(big, 4 * chunk));
  std::memset(big, 0x11, 4 * chunk);
  give_system_chunks(big, 4 * chunk);
  CHECK(state_of(big) == MEM_FREE);
  CHECK(take_system_chunks(0, chunk) == nullptr);
  CHECK(take_system_chunks(chunk, 3 * chunk) == nullptr);            // not a power of two
  CHECK(take_system_chunks(std::size_t{1} << 50, chunk) == nullptr); // refused unasked
  CHECK(take_system_chunks(std::size_t{1} << 45, chunk) == nullptr); // past the commit limit
}

TEST_CASE("windows pages: the system page heap takes chunks as it grows and gives them back") {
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
  void* large = pages::allocate(2 * chunk);        // above half a chunk: committed for itself
  REQUIRE(large);
  CHECK(aligned(large, 2 * chunk));
  pages::deallocate(large, 2 * chunk);
  CHECK(state_of(large) == MEM_FREE);
}
