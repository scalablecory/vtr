// The one arena (decision 0114): the inline bump, pages kept current or not, runs,
// the spare heap page, refusals, alignment, rewind across pages and runs, release, adopt, a
// self-held release, peaks, a caller's room, extend and shrink, typed allocation and the test
// memory.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using vtr::alloc::arena;
using vtr::alloc::page_supply;
using vtr::alloc::testing::test_memory;
using vtr::testing::panics;

namespace {

constexpr std::size_t header = arena::header_bytes;
// A pool page of 1024 bytes leaves this much room.
constexpr std::size_t page_room = 1024 - header;

std::byte* bytes(void* p) { return static_cast<std::byte*>(p); }
bool aligned_to(const void* p, std::size_t a) {
  return reinterpret_cast<std::uintptr_t>(p) % a == 0;
}

struct entry { // a parser's field entry: 32 bytes on 64-bit targets, alignment 8
  const char* name;
  std::size_t name_size;
  const char* value;
  std::size_t value_size;
};

// Over a pool of `Size`-byte buffers: the page's room is the buffer size (rounded down to
// 16) less the header, read from the pool at run time. A request of exactly the room takes
// a page; one byte more is a run of its own. Returns whether every check held.
template <std::uint32_t Size>
bool pages_sized_by_the_pool() {
  vtr::fixed_buffer_pool<Size, 2> pool;
  test_memory mem(&pool);
  arena a(mem);
  const std::size_t room = Size / 16 * 16 - header;
  void* whole = a.allocate(room, 8);
  void* over = a.allocate(room + 1, 8);
  void* small = a.allocate(16, 8); // the whole page was used: another page
  const bool ok = whole != nullptr && over != nullptr && small != nullptr &&
                  pool.available() == 0 && mem.takes == 1 && mem.live_bytes == header + room + 1 &&
                  a.held() == 2 * std::size_t{Size} + header + room + 1;
  a.release();
  return ok && pool.available() == 2 && mem.live == 0;
}

} // namespace

// ---------------------------------------------------------------- the inline path

TEST_CASE("arena: seven words, a header of six rounded to sixteen, an allocation source") {
  CHECK_EQ(sizeof(arena), 7 * sizeof(void*));
  CHECK_EQ(arena::header_bytes, sizeof(void*) == 8 ? 48u : 32u);
  CHECK(vtr::alloc::allocation_source<arena>);
}

TEST_CASE("arena: allocations in a page are consecutive, each at its alignment") {
  vtr::fixed_buffer_pool<1024, 2> pool;
  test_memory mem(&pool);
  arena a(mem);
  void* e = a.allocate(sizeof(entry), alignof(entry));
  REQUIRE(e != nullptr);
  CHECK(aligned_to(e, alignof(entry)));
  void* t = a.allocate(5, 1);
  CHECK_EQ(bytes(t), bytes(e) + sizeof(entry));
  void* f = a.allocate(sizeof(entry), alignof(entry)); // padded from 37 to 40 past e
  CHECK_EQ(bytes(f), bytes(e) + 40);
  void* g = a.allocate(1, 16);
  CHECK_EQ(bytes(g), bytes(e) + 80); // 72 rounded up to 16 past a 16-aligned start
  CHECK_EQ(a.used(), 81u);
  CHECK_EQ(pool.available(), 1u); // one page for all of them
  CHECK_EQ(mem.takes, 0u);        // and nothing from the heap
}

TEST_CASE("arena: a zero-byte allocation never fails and takes no room") {
  test_memory mem;
  mem.none = true;
  arena a(mem);
  void* p = a.allocate(0, 8);
  CHECK(p != nullptr);
  volatile std::size_t wide = 256; // a run-time alignment
  void* q = a.allocate(0, wide);
  CHECK(q != nullptr && aligned_to(q, 256));
  CHECK_EQ(a.used(), 0u);
  CHECK_EQ(a.held(), 0u);
  CHECK_EQ(mem.takes, 0u);
  CHECK_EQ(mem.memory().stats.refusals, 0u);
}

// ---------------------------------------------------------------- pages and runs

TEST_CASE("arena: a page that leaves more room than the current one becomes current") {
  vtr::fixed_buffer_pool<1024, 4> pool;
  test_memory mem(&pool);
  arena a(mem);
  void* big = a.allocate(page_room - 40, 8); // the first page: 40 bytes left
  REQUIRE(big != nullptr);
  void* p = a.allocate(100, 8); // not in 40: a second page, which becomes current
  REQUIRE(p != nullptr);
  CHECK_EQ(pool.available(), 2u);
  void* q = a.allocate(8, 8); // from the second page, after p
  CHECK_EQ(bytes(q), bytes(p) + 104);
  CHECK_EQ(a.used(), page_room - 40 + 104 + 8);
  CHECK_EQ(mem.memory().stats.pages_taken, 2u);
}

TEST_CASE("arena: a page that leaves less room holds its request alone; the current stays") {
  vtr::fixed_buffer_pool<1024, 4> pool;
  test_memory mem(&pool);
  arena a(mem);
  void* first = a.allocate(100, 8); // the current page: page_room - 100 left
  REQUIRE(first != nullptr);
  void* alone = a.allocate(page_room - 8, 8); // a second page, 8 bytes left: not current
  REQUIRE(alone != nullptr);
  CHECK_EQ(pool.available(), 2u);
  void* next = a.allocate(16, 8); // still from the first page
  CHECK_EQ(bytes(next), bytes(first) + 104);
  CHECK_EQ(a.used(), 104 + page_room - 8 + 16);
}

TEST_CASE("arena: a request larger than a page's room is a run of exactly its size") {
  vtr::fixed_buffer_pool<1024, 4> pool;
  test_memory mem(&pool);
  arena a(mem);
  void* small = a.allocate(16, 8);
  void* run = a.allocate(5000, 8);
  REQUIRE(run != nullptr);
  CHECK_EQ(mem.takes, 1u);
  CHECK_EQ(mem.live_bytes, header + 5000);
  CHECK_EQ(pool.available(), 3u);
  void* after = a.allocate(16, 8); // a run never becomes current
  CHECK_EQ(bytes(after), bytes(small) + 16);
  CHECK_EQ(a.held(), 1024 + header + 5000);
  CHECK_EQ(mem.memory().stats.runs_taken, 1u);
}

TEST_CASE("arena: a page the pool refuses comes from the heap, and becomes current") {
  vtr::fixed_buffer_pool<1024, 1> pool;
  auto taken = pool.try_acquire(); // the pool is empty
  test_memory mem(&pool);
  arena a(mem);
  void* p = a.allocate(100, 8);
  REQUIRE(p != nullptr);
  CHECK_EQ(bytes(a.allocate(8, 8)), bytes(p) + 104);
  CHECK_EQ(mem.takes, 1u);
  CHECK_EQ(mem.live_bytes, 1024u);
  CHECK_EQ(mem.memory().stats.pages_taken, 0u);
  CHECK_EQ(mem.memory().stats.runs_taken, 1u);
}

TEST_CASE("arena: the page size is the pool's buffer size, whatever it is") {
  CHECK(pages_sized_by_the_pool<256>());
  CHECK(pages_sized_by_the_pool<1000>()); // not a multiple of 16: the room rounds down
  CHECK(pages_sized_by_the_pool<4096>());
  CHECK(pages_sized_by_the_pool<65536>()); // larger than any request here needs
  // A 64 KiB buffer holds 10 KiB as a page, where a 4 KiB pool would need a run.
  vtr::fixed_buffer_pool<65536, 1> big;
  test_memory mem(&big);
  arena a(mem);
  void* p = a.allocate(10240, 8);
  void* q = a.allocate(10240, 8);
  CHECK_EQ(bytes(q), bytes(p) + 10240);
  CHECK_EQ(mem.takes, 0u);
  CHECK_EQ(big.available(), 0u);
}

TEST_CASE("arena: with no pool, pages of page_bytes come from the heap") {
  test_memory mem(nullptr, 2048);
  arena a(mem);
  void* p = a.allocate(10, 8);
  void* q = a.allocate(10, 8);
  CHECK_EQ(bytes(q), bytes(p) + 16);
  CHECK_EQ(mem.takes, 1u);
  CHECK_EQ(mem.live_bytes, 2048u);
  CHECK_EQ(mem.memory().stats.pages_taken, 1u);
  a.release();
  CHECK_EQ(mem.memory().stats.pages_given, 1u);
  CHECK_EQ(mem.memory().stats.runs_given, 0u);
  CHECK_EQ(mem.gives, 1u);
}

TEST_CASE("arena: the default memory takes pages and runs from default_pool") {
  page_supply mem;
  {
    arena a(mem);
    auto* p = static_cast<char*>(a.allocate(100, 8));
    REQUIRE(p != nullptr);
    std::memset(p, 1, 100);
    auto* big = static_cast<char*>(a.allocate(10000, 8));
    REQUIRE(big != nullptr);
    std::memset(big, 2, 10000);
  }
  CHECK_EQ(mem.stats.pages_taken, 1u);
  CHECK_EQ(mem.stats.pages_given, 1u);
  CHECK_EQ(mem.stats.runs_taken, 1u);
  CHECK_EQ(mem.stats.runs_given, 1u);
  CHECK_EQ(mem.stats.arenas, 1u);
}

// ---------------------------------------------------------------- the spare page

TEST_CASE("arena: a heap page given back is the memory's spare, and the next arena takes it") {
  test_memory mem(nullptr, 2048);
  mem.memory().keep_spare = true;
  void* first = nullptr;
  {
    arena a(mem);
    first = a.allocate(10, 8);
    REQUIRE(first != nullptr);
  }
  CHECK_EQ(mem.takes, 1u);
  CHECK_EQ(mem.gives, 0u); // kept, not given
  CHECK(mem.memory().spare.page != nullptr);
  {
    arena b(mem);
    void* again = b.allocate(100, 16);
    CHECK(again == first); // the same page, its room from the start
    CHECK_EQ(b.held(), 2048u);
    CHECK(mem.memory().spare.page == nullptr);
    void* more = b.allocate(10, 8); // the same page, after it
    CHECK_EQ(bytes(more), bytes(again) + 104);
  }
  CHECK_EQ(mem.takes, 1u);
  const vtr::alloc::arena_stats& s = mem.memory().stats;
  CHECK_EQ(s.pages_taken, 2u); // counted per arena, wherever the page came from
  CHECK_EQ(s.pages_given, 2u);
  CHECK_EQ(s.arenas, 2u);
  mem.memory().spare.drain();
  CHECK_EQ(mem.gives, 1u);
  CHECK_EQ(mem.live, 0u);
}

TEST_CASE("arena: past the one spare, heap pages go back at once") {
  test_memory mem(nullptr, 2048);
  mem.memory().keep_spare = true;
  {
    arena a(mem), b(mem), c(mem);
    REQUIRE(a.allocate(10, 8) != nullptr);
    REQUIRE(b.allocate(10, 8) != nullptr);
    REQUIRE(c.allocate(10, 8) != nullptr);
    // An arena of a page and a run: the run goes back, the page is the spare. The other
    // pages go back when a spare is kept.
    REQUIRE(c.allocate(4000, 8) != nullptr);
    CHECK_EQ(mem.live, 4u);
    c.release();
    CHECK_EQ(mem.live, 3u);
    CHECK(mem.memory().spare.page != nullptr);
  }
  CHECK_EQ(mem.live, 1u); // the spare
  CHECK_EQ(mem.gives, 3u);
  CHECK(mem.memory().spare.page != nullptr);
}

TEST_CASE("arena: a spare of another page size, or under other hooks, goes back and is not "
          "taken") {
  test_memory mem(nullptr, 2048);
  mem.memory().keep_spare = true;
  {
    arena a(mem);
    REQUIRE(a.allocate(10, 8) != nullptr);
  }
  mem.memory().page_bytes = 4096;
  {
    arena b(mem);
    REQUIRE(b.allocate(10, 8) != nullptr);
    CHECK_EQ(b.held(), 4096u); // a page of the new size
  }
  CHECK_EQ(mem.takes, 2u);
  CHECK_EQ(mem.gives, 1u); // the 2048-byte spare
  CHECK_EQ(mem.memory().spare.bytes, 4096u);
  test_memory other(nullptr, 4096);
  mem.memory().ctx = &other; // the same functions over another heap
  {
    arena c(mem);
    REQUIRE(c.allocate(10, 8) != nullptr);
  }
  CHECK_EQ(mem.gives, 2u); // the spare went back to the heap it came from
  CHECK_EQ(mem.live, 0u);
  CHECK_EQ(other.takes, 1u);
  mem.memory().spare.drain();
  CHECK_EQ(other.live, 0u);
}

TEST_CASE("arena: with keep_spare false every heap page goes back") {
  test_memory mem(nullptr, 2048);
  {
    arena a(mem);
    REQUIRE(a.allocate(10, 8) != nullptr);
  }
  CHECK_EQ(mem.gives, 1u);
  CHECK(mem.memory().spare.page == nullptr);
}

TEST_CASE("arena: the memory's destruction gives its spare back") {
  test_memory heap(nullptr, 0);
  {
    page_supply memory{
        .page_bytes = 1024, .take = heap.memory().take, .give = heap.memory().give, .ctx = &heap};
    {
      arena a(memory);
      REQUIRE(a.allocate(10, 8) != nullptr);
    }
    CHECK_EQ(heap.live, 1u);
  }
  CHECK_EQ(heap.live, 0u);
  CHECK_EQ(heap.gives, 1u);
}

TEST_CASE("arena: arenas over the default memory take pages past the heap's first chunk on "
          "demand, and give all but the spare back") {
  // More pages at once than one of default_pool's chunks holds: the heap takes further
  // chunks from the page source as the arenas ask, nothing reserved up front.
  constexpr std::size_t chunk = VTR_ALLOC_CPU_CHUNK_BYTES; // default_pool's chunk
  constexpr std::size_t count = 2 * chunk / 4096 + 8;
  const vtr::alloc::pool_stats before = vtr::alloc::default_pool::stats();
  page_supply memory;
  {
    std::optional<arena> arenas[count];
    std::uintptr_t low = UINTPTR_MAX, high = 0;
    for (std::optional<arena>& a : arenas) {
      a.emplace(memory);
      void* p = a->allocate(100, 8);
      REQUIRE(p != nullptr);
      std::memset(p, 1, 100);
      low = std::min(low, reinterpret_cast<std::uintptr_t>(p));
      high = std::max(high, reinterpret_cast<std::uintptr_t>(p));
    }
    CHECK(high - low > chunk); // past the first chunk
    CHECK_EQ(memory.stats.pages_taken, count);
    CHECK_EQ(memory.stats.refusals, 0u);
  }
  CHECK_EQ(memory.stats.pages_given, count);
  CHECK(memory.spare.page != nullptr);
  const vtr::alloc::pool_stats kept = vtr::alloc::default_pool::stats();
  CHECK_EQ((kept.allocations + kept.large) - (before.allocations + before.large), count);
  CHECK_EQ((kept.frees + kept.large_frees) - (before.frees + before.large_frees), count - 1);
  memory.spare.drain();
  const vtr::alloc::pool_stats after = vtr::alloc::default_pool::stats();
  CHECK_EQ((after.frees + after.large_frees) - (before.frees + before.large_frees), count);
}

// ---------------------------------------------------------------- refusals and alignment

TEST_CASE("arena: memory that refuses is nullptr, counted, and the arena goes on") {
  vtr::fixed_buffer_pool<1024, 1> pool;
  test_memory mem(&pool);
  mem.none = true;
  arena a(mem);
  void* p = a.allocate(100, 8); // the page
  REQUIRE(p != nullptr);
  CHECK(a.allocate(5000, 8) == nullptr);      // a run: refused
  CHECK(a.allocate(page_room, 8) == nullptr); // a page: pool, heap page and run refused
  CHECK_EQ(mem.memory().stats.refusals, 2u);
  CHECK(a.allocate(8, 8) != nullptr);                           // the page still serves
  CHECK(a.allocate(vtr::alloc::max_request + 1, 8) == nullptr); // never asked of the heap
  CHECK_EQ(mem.memory().stats.refusals, 3u);
  CHECK_EQ(mem.takes, 3u);
}

TEST_CASE("arena: alignments above sixteen and run-time ones are honoured, in pages and runs") {
  vtr::fixed_buffer_pool<1024, 2> pool;
  test_memory mem(&pool);
  arena a(mem);
  (void)a.allocate(1, 1);
  void* p = a.allocate(10, 64);
  CHECK(aligned_to(p, 64));
  volatile std::size_t at = 8;
  void* q = a.allocate(3, at);
  CHECK_EQ(bytes(q), bytes(p) + 16);
  void* r = a.allocate(2000, 4096); // a run padded for its alignment
  CHECK(aligned_to(r, 4096));
  CHECK_EQ(mem.live_bytes, header + 2000 + 4096 - arena::fast_align);
  (void)a.allocate(200, 1);                   // the current page is used past 128
  void* s = a.allocate(page_room - 128, 128); // a fresh page, its start padded to 128
  CHECK(aligned_to(s, 128));
  CHECK_EQ(pool.available(), 0u);
}

TEST_CASE("arena: an alignment that is not a power of two panics") {
  CHECK(panics([] {
    test_memory mem;
    arena a(mem);
    volatile std::size_t three = 3;
    (void)a.allocate(8, three);
  }));
  CHECK(panics([] {
    test_memory mem(nullptr, 1024);
    arena a(mem);
    (void)a.allocate(8, 8); // a page, so the inline path has room to serve the next
    (void)a.allocate(8, 3);
  }));
  CHECK(panics([] { // a run-time one, with room for it in the page
    test_memory mem(nullptr, 1024);
    arena a(mem);
    (void)a.allocate(8, 8);
    volatile std::size_t three = 3;
    (void)a.allocate(8, three);
  }));
}

// ---------------------------------------------------------------- marks and rewind

TEST_CASE("arena: rewind gives back the pages and runs taken after the mark") {
  vtr::fixed_buffer_pool<1024, 8> pool;
  test_memory mem(&pool);
  arena a(mem);
  void* first = a.allocate(64, 8);
  const arena::position m = a.mark();
  (void)a.allocate(page_room - 64 - 12, 8); // the first page: 12 left
  (void)a.allocate(500, 8);                 // a second page, current
  (void)a.allocate(5000, 8);                // a run
  (void)a.allocate(700, 8);                 // a third page, not current
  CHECK_EQ(pool.available(), 5u);
  CHECK_EQ(mem.live, 1u);
  a.rewind(m);
  CHECK_EQ(pool.available(), 7u);
  CHECK_EQ(mem.live, 0u);
  CHECK_EQ(a.used(), 64u);
  CHECK_EQ(a.held(), 1024u);
  void* again = a.allocate(16, 8);
  CHECK_EQ(bytes(again), bytes(first) + 64);
  CHECK_EQ(mem.memory().stats.pages_given, 2u);
  CHECK_EQ(mem.memory().stats.runs_given, 1u);
}

TEST_CASE("arena: a mark taken before the first page rewinds to an empty arena") {
  vtr::fixed_buffer_pool<1024, 2> pool;
  test_memory mem(&pool);
  arena a(mem);
  const arena::position m = a.mark();
  (void)a.allocate(64, 8);
  a.rewind(m);
  CHECK_EQ(pool.available(), 2u);
  CHECK_EQ(a.used(), 0u);
  CHECK_EQ(a.held(), 0u);
  CHECK(a.allocate(0, 8) != nullptr);
  CHECK(a.allocate(8, 8) != nullptr);
  CHECK_EQ(pool.available(), 1u); // a fresh page: nothing is left of the one given back
}

TEST_CASE("arena: rewinding to a position already rewound past panics") {
  CHECK(panics([] {
    vtr::fixed_buffer_pool<1024, 4> pool;
    test_memory mem(&pool);
    arena a(mem);
    const arena::position early = a.mark();
    (void)a.allocate(page_room, 8);
    (void)a.allocate(page_room, 8); // a second page
    const arena::position late = a.mark();
    a.rewind(early);
    a.rewind(late); // its blocks are gone
  }));
}

TEST_CASE("arena: a rewind to a position in the current page past where the page is keeps the "
          "page where it is") {
  vtr::fixed_buffer_pool<1024, 4> pool;
  test_memory mem(&pool);
  arena a(mem);
  (void)a.allocate(8, 8);
  const arena::position early = a.mark();
  (void)a.allocate(8, 8);
  const arena::position late = a.mark();
  a.rewind(early);
  (void)a.allocate(1000, 8); // a run after early, at what late names
  CHECK_EQ(mem.live, 1u);
  a.rewind(late); // the same page, further on: the run goes, the page stays at early
  CHECK_EQ(mem.live, 0u);
  CHECK_EQ(a.used(), 8u);
}

// ---------------------------------------------------------------- release and adopt

TEST_CASE("arena: release gives every block back and leaves the arena usable") {
  vtr::fixed_buffer_pool<1024, 4> pool;
  test_memory mem(&pool);
  {
    arena a(mem);
    (void)a.allocate(100, 8);
    (void)a.allocate(5000, 8);
    (void)a.allocate(page_room, 8);
    a.release();
    CHECK_EQ(pool.available(), 4u);
    CHECK_EQ(mem.live, 0u);
    CHECK_EQ(a.used(), 0u);
    CHECK_EQ(a.held(), 0u);
    CHECK_EQ(mem.memory().stats.arenas, 1u);
    a.release(); // empty: nothing given, not counted
    CHECK_EQ(mem.memory().stats.arenas, 1u);
    CHECK(a.allocate(16, 8) != nullptr);
    CHECK_EQ(pool.available(), 3u);
  } // the destructor releases
  CHECK_EQ(pool.available(), 4u);
  CHECK_EQ(mem.memory().stats.arenas, 2u);
  CHECK_EQ(mem.gives, mem.takes);
}

TEST_CASE("arena: adopt takes the blocks whole and leaves the other arena empty") {
  vtr::fixed_buffer_pool<1024, 4> pool;
  test_memory mem(&pool);
  arena request(mem);
  auto* text = static_cast<char*>(request.allocate(6, 1));
  std::memcpy(text, "kept!", 6);
  (void)request.allocate(5000, 8);
  const std::size_t used = request.used();
  {
    arena holder(mem);
    holder.adopt(request);
    CHECK_EQ(request.used(), 0u);
    CHECK_EQ(request.held(), 0u);
    CHECK_EQ(request.peak(), used); // its peak is kept
    CHECK_EQ(holder.used(), used);
    CHECK_EQ(std::string_view(text), "kept!");
    void* next = holder.allocate(8, 8); // the adopted position goes on
    CHECK_EQ(bytes(next), reinterpret_cast<std::byte*>(text) + 8);
    request.release(); // owns nothing now
    CHECK_EQ(pool.available(), 3u);
    CHECK_EQ(std::string_view(text), "kept!");
  }
  CHECK_EQ(pool.available(), 4u);
  CHECK_EQ(mem.live, 0u);
}

TEST_CASE("arena: adopt into an arena that holds a block, or over other memory, panics") {
  CHECK(panics([] {
    test_memory mem(nullptr, 1024);
    arena a(mem);
    arena b(mem);
    (void)a.allocate(8, 8);
    (void)b.allocate(8, 8);
    b.adopt(a);
  }));
  CHECK(panics([] {
    test_memory one(nullptr, 1024);
    test_memory two(nullptr, 1024);
    arena a(one);
    arena b(two);
    (void)a.allocate(8, 8);
    b.adopt(a);
  }));
}

TEST_CASE("arena: an arena that lives in its own newest block releases itself") {
  test_memory mem(nullptr, header + sizeof(arena) + 64); // heap pages, poisoned when freed
  arena outer(mem);
  (void)outer.allocate(5000, 8);                               // a run: the older block
  void* place = outer.allocate(sizeof(arena), alignof(arena)); // a page: the newest
  REQUIRE(place != nullptr);
  auto* self = ::new (place) arena(mem.memory());
  self->adopt(outer);
  (void)self->allocate(8, 8);
  self->release(); // gives back the page it lives in first, then the run
  CHECK_EQ(mem.takes, 2u);
  CHECK_EQ(mem.gives, 2u);
  CHECK_EQ(mem.live, 0u);
  CHECK_EQ(outer.held(), 0u);
}

// ---------------------------------------------------------------- peaks

TEST_CASE("arena: the peak survives rewind, shrink and release, in the arena and its memory") {
  vtr::fixed_buffer_pool<1024, 4> pool;
  test_memory mem(&pool);
  arena a(mem);
  (void)a.allocate(100, 8);
  const arena::position m = a.mark();
  (void)a.allocate(200, 8);
  CHECK_EQ(a.peak(), 304u);
  a.rewind(m);
  CHECK_EQ(a.used(), 100u);
  CHECK_EQ(a.peak(), 304u);
  CHECK_EQ(mem.memory().stats.peak_used, 304u);
  void* p = a.allocate(300, 8); // 104 + 300
  CHECK(a.shrink(p, 300, 0));
  CHECK_EQ(a.used(), 104u);
  CHECK_EQ(a.peak(), 404u);
  (void)a.allocate(5000, 8);
  CHECK_EQ(a.peak(), 104 + 5000u);
  CHECK_EQ(mem.memory().stats.peak_held, 1024 + header + 5000);
  a.release();
  CHECK_EQ(a.used(), 0u);
  CHECK_EQ(a.peak(), 104 + 5000u);
  CHECK_EQ(mem.memory().stats.peak_used, 104 + 5000u);
}

// ---------------------------------------------------------------- a caller's room

TEST_CASE("arena: a caller's room serves first, refuses when full alone, and is kept") {
  alignas(16) std::byte room[256];
  arena a(std::span<std::byte>(room), nullptr);
  CHECK_EQ(a.held(), 256u);
  void* p = a.allocate(16, 8);
  CHECK_EQ(bytes(p), room + header);
  CHECK(a.allocate(256, 8) == nullptr);               // no memory beyond the room
  CHECK(a.allocate(256 - header - 16, 8) != nullptr); // the rest of the room
  a.release();
  CHECK_EQ(a.held(), 256u);
  CHECK_EQ(a.used(), 0u);
  CHECK_EQ(bytes(a.allocate(16, 8)), room + header); // the room again
}

TEST_CASE("arena: release empties a room held alone in place, its peak in its memory's stats") {
  test_memory mem;
  alignas(16) std::byte room[256];
  arena a(std::span<std::byte>(room), &mem.memory());
  CHECK(a.allocate(40, 8) != nullptr);
  a.release();
  CHECK_EQ(a.used(), 0u);
  CHECK_EQ(a.peak(), 40u);
  CHECK_EQ(mem.memory().stats.peak_used, 40u);
  CHECK_EQ(mem.memory().stats.arenas, 0u); // nothing was given back
  CHECK_EQ(mem.takes, 0u);
  CHECK_EQ(bytes(a.allocate(16, 8)), room + header); // the room again, from its start
  CHECK_EQ(bytes(a.allocate(16, 8)), room + header + 16);
}

TEST_CASE("arena: a full room draws from its memory, which release gives back") {
  vtr::fixed_buffer_pool<1024, 2> pool;
  test_memory mem(&pool);
  alignas(16) std::byte room[128];
  arena a(std::span<std::byte>(room), &mem.memory());
  void* p = a.allocate(64, 8);
  CHECK_EQ(bytes(p), room + header);
  void* q = a.allocate(64, 8); // 16 left in the room: a page, which becomes current
  CHECK(q != nullptr && (bytes(q) < room || bytes(q) >= room + 128));
  CHECK_EQ(pool.available(), 1u);
  a.release();
  CHECK_EQ(pool.available(), 2u);
  CHECK_EQ(mem.memory().stats.arenas, 1u);
  CHECK_EQ(bytes(a.allocate(8, 8)), room + header);
}

TEST_CASE("arena: a room is aligned inside, and one too small for its header is none") {
  alignas(16) std::byte room[256];
  arena a(std::span<std::byte>(room + 3, 200), nullptr);
  CHECK_EQ(bytes(a.allocate(1, 1)), room + 16 + header);
  CHECK_EQ(a.held(), 176u); // from room + 16 to room + 203 rounded down to 16
  arena tiny(std::span<std::byte>(room, header), nullptr);
  CHECK_EQ(tiny.held(), 0u);
  CHECK(tiny.allocate(1, 1) == nullptr);
  arena none(std::span<std::byte>{}, nullptr);
  CHECK(none.allocate(1, 1) == nullptr);
}

// ---------------------------------------------------------------- extend and shrink

TEST_CASE("arena: extend grows the newest allocation in place when the page has room") {
  vtr::fixed_buffer_pool<1024, 2> pool;
  test_memory mem(&pool);
  arena a(mem);
  void* p = a.allocate(32, 8);
  CHECK(a.extend(p, 32, 64));
  void* q = a.allocate(8, 8);
  CHECK_EQ(bytes(q), bytes(p) + 64);
  CHECK(!a.extend(p, 64, 128));      // not the newest
  CHECK(!a.extend(q, 8, 4));         // smaller: shrink's
  CHECK(!a.extend(q, 8, page_room)); // past the page
  CHECK(a.extend(q, 8, page_room - 64));
  CHECK_EQ(a.used(), page_room);
}

TEST_CASE("arena: shrink gives back the newest allocation's tail, and nothing otherwise") {
  vtr::fixed_buffer_pool<1024, 2> pool;
  test_memory mem(&pool);
  arena a(mem);
  void* p = a.allocate(256, 8);
  void* q = a.allocate(64, 8);
  CHECK(!a.shrink(p, 256, 16)); // not the newest
  CHECK(!a.shrink(q, 64, 128)); // larger: extend's
  CHECK(a.shrink(q, 64, 24));
  CHECK_EQ(a.used(), 256u + 24);
  CHECK_EQ(bytes(a.allocate(8, 8)), bytes(q) + 24);
  void* run = a.allocate(5000, 8);
  CHECK(!a.shrink(run, 5000, 10)); // a run is never current
}

// ---------------------------------------------------------------- typed allocation

TEST_CASE("arena: make, make_array and copy, and nullptr or empty when refused") {
  test_memory mem;
  arena a(mem);
  entry* e = a.make<entry>(entry{"a", 1, "b", 1});
  REQUIRE(e != nullptr);
  CHECK_EQ(e->value_size, 1u);
  std::span<entry> many = a.make_array<entry>(3);
  REQUIRE(many.size() == 3);
  CHECK(many[2].name == nullptr); // value-initialized
  const auto text = a.copy("field");
  REQUIRE(text.has_value());
  CHECK_EQ(*text, std::string_view("field"));
  const auto none = a.copy("");
  CHECK(none.has_value() && none->empty());
  // A count whose size wraps to a small one (sizeof(entry) * 2 bytes) is refused.
  CHECK(a.make_array<entry>(SIZE_MAX / sizeof(entry) + 3).empty());
  mem.none = true;
  CHECK(a.make<entry>() == nullptr);
  CHECK(a.make_array<entry>(2).data() == nullptr);
  CHECK(!a.copy("x").has_value());
}

TEST_CASE("arena: `if (!x)` says no for make, make_array and copy, and none is a yes") {
  test_memory mem;
  arena a(mem);
  CHECK(a.make<entry>() && a.make_array<entry>(2) && a.copy("x"));
  CHECK(a.make_array<entry>(0) && a.copy(""));
  CHECK(a.make_array<entry>(0).empty());
  CHECK(!a.make_array<entry>(SIZE_MAX / sizeof(entry) + 3));
  mem.none = true;
  CHECK(!a.make<entry>());
  CHECK(!a.make_array<entry>(2));
  CHECK(!a.copy("x"));
}

TEST_CASE("arena: what make_array gives is a view, and can be cut like a span") {
  using numbers = vtr::alloc::arena_array<int>;
  CHECK(std::ranges::view<numbers> && std::ranges::borrowed_range<numbers>);
  test_memory mem;
  arena a(mem);
  numbers all = a.make_array<int>(4);
  REQUIRE(static_cast<bool>(all));
  std::ranges::iota(all, 1);
  // The view outlives the array it was made of, so it must refer to the elements.
  const auto rest = [](numbers of) { return of | std::views::drop(1); }(all);
  CHECK(std::ranges::equal(rest, std::array{2, 3, 4}));
  all = all.first(2);
  CHECK(std::ranges::equal(all, std::array{1, 2}));
  all = {};
  CHECK(!all);
}

TEST_CASE("arena: make aligns for its type, and make_array zeroes reused memory") {
  vtr::fixed_buffer_pool<1024, 1> pool;
  test_memory mem(&pool);
  arena a(mem);
  (void)a.allocate(1, 1);
  const arena::position m = a.mark();
  entry* e = a.make<entry>();
  REQUIRE(e != nullptr);
  CHECK(aligned_to(e, alignof(entry)));
  std::memset(static_cast<void*>(e), 0xff, sizeof(entry));
  a.rewind(m);
  std::span<entry> again = a.make_array<entry>(1);
  REQUIRE(again.data() == e); // the same bytes
  CHECK(again[0].name == nullptr && again[0].value_size == 0);
}

// ---------------------------------------------------------------- the test memory

TEST_CASE("arena: test_memory fails its k-th take, every take, or past max_live") {
  test_memory mem;
  {
    arena a(mem);
    mem.fail_at = 2;
    CHECK(a.allocate(1, 1) != nullptr);
    CHECK(a.allocate(1, 1) == nullptr);
    CHECK(a.allocate(1, 1) != nullptr);
    CHECK_EQ(mem.takes, 3u);
    CHECK_EQ(mem.refused, 1u);
    mem.max_live = 2;
    CHECK(a.allocate(1, 1) == nullptr);
    CHECK_EQ(mem.live, 2u);
  }
  CHECK_EQ(mem.gives, 2u);
  CHECK_EQ(mem.live, 0u);
  CHECK_EQ(mem.live_bytes, 0u);
  CHECK_EQ(mem.memory().stats.refusals, 2u);
}

// ---------------------------------------------------------------- the spare's edges

namespace {
// A give that forwards to test_memory's and counts: other hooks over the same heap.
void (*forwarded_give)(void*, void*, std::size_t, std::size_t) noexcept = nullptr;
int other_gives = 0;
void counting_give(void* ctx, void* p, std::size_t bytes, std::size_t align) noexcept {
  ++other_gives;
  forwarded_give(ctx, p, bytes, align);
}
} // namespace

TEST_CASE("arena: an empty arena's first allocation above sixteen from the spare is aligned") {
  test_memory mem(nullptr, 2048);
  mem.memory().keep_spare = true;
  {
    arena a(mem);
    REQUIRE(a.allocate(10, 8) != nullptr);
  }
  {
    arena b(mem);
    for (int i = 0; i < 4; ++i) { // the spare's room starts on 16, so some start misses 64
      void* p = b.allocate(10, 64);
      REQUIRE(p != nullptr);
      CHECK(aligned_to(p, 64));
      b.release();
    }
  }
  mem.memory().spare.drain();
}

TEST_CASE("arena: an empty arena's first request larger than the spare's room is a run") {
  test_memory mem(nullptr, 2048);
  mem.memory().keep_spare = true;
  {
    arena a(mem);
    REQUIRE(a.allocate(10, 8) != nullptr);
  }
  {
    arena b(mem);
    REQUIRE(b.allocate(4000, 8) != nullptr);
    CHECK_EQ(b.held(), header + 4000);
    CHECK(mem.memory().spare.page != nullptr); // still kept
  }
  mem.memory().spare.drain();
  CHECK_EQ(mem.live, 0u);
}

TEST_CASE("arena: a spare kept under another give goes back through it, from either take") {
  test_memory mem(nullptr, 2048);
  mem.memory().keep_spare = true;
  forwarded_give = mem.memory().give;
  other_gives = 0;
  {
    arena a(mem);
    REQUIRE(a.allocate(10, 8) != nullptr);
  }
  mem.memory().give = &counting_give;
  { // an empty arena's first take
    arena b(mem);
    REQUIRE(b.allocate(10, 8) != nullptr);
    CHECK_EQ(mem.takes, 2u); // not the spare
    CHECK_EQ(other_gives, 0);
    CHECK_EQ(mem.gives, 1u); // the spare, through the give it was kept with
  }
  mem.memory().give = forwarded_give;
  { // a page after a run: take_page's check
    arena c(mem);
    REQUIRE(c.allocate(5000, 8) != nullptr);
    REQUIRE(c.allocate(10, 8) != nullptr);
    CHECK_EQ(mem.takes, 4u); // the run and a fresh page
  }
  mem.memory().spare.drain();
  CHECK_EQ(mem.live, 0u);
}

TEST_CASE("arena: a spare kept before a pool was set goes back at the next take, and the pool "
          "serves") {
  test_memory mem(nullptr, 2048);
  mem.memory().keep_spare = true;
  {
    arena a(mem);
    REQUIRE(a.allocate(10, 8) != nullptr);
  }
  REQUIRE(mem.memory().spare.page != nullptr);
  vtr::fixed_buffer_pool<1024, 2> pool;
  mem.memory().pages = &pool;
  {
    arena b(mem); // empty: its first take must not be the heap spare
    REQUIRE(b.allocate(10, 8) != nullptr);
    CHECK_EQ(pool.available(), 1u);
    CHECK(mem.memory().spare.page == nullptr);
    CHECK_EQ(mem.gives, 1u); // the spare, at once
  }
  CHECK_EQ(mem.live, 0u);
  mem.memory().pages = nullptr;
}

TEST_CASE("arena: a spare kept before pages became too small goes back at the next take") {
  test_memory mem(nullptr, 2048);
  mem.memory().keep_spare = true;
  {
    arena a(mem);
    REQUIRE(a.allocate(10, 8) != nullptr);
  }
  mem.memory().page_bytes = header; // no room: every request is a run
  {
    arena b(mem);
    REQUIRE(b.allocate(10, 8) != nullptr);
    CHECK(mem.memory().spare.page == nullptr);
    CHECK_EQ(mem.gives, 1u);
  }
  CHECK_EQ(mem.live, 0u);
}

// ---------------------------------------------------------------- zero bytes, marks

TEST_CASE("arena: a zero-byte allocation moves the page's position to its alignment up to "
          "sixteen, and leaves it above") {
  vtr::fixed_buffer_pool<1024, 1> pool;
  test_memory mem(&pool);
  arena a(mem);
  void* p = a.allocate(1, 1);
  REQUIRE(p != nullptr);
  void* z = a.allocate(0, 16);
  CHECK(z != nullptr && aligned_to(z, 16));
  CHECK_EQ(a.used(), 16u);   // the padding, as any allocation at 16
  CHECK(!a.extend(p, 1, 2)); // p is no longer the newest allocation
  void* wide = a.allocate(0, 64);
  CHECK(wide != nullptr && aligned_to(wide, 64));
  CHECK_EQ(a.used(), 16u); // above fast_align: the position stays
  CHECK(a.extend(z, 0, 4));
}

TEST_CASE("arena: shrinking an allocation made before a mark leaves the mark usable") {
  vtr::fixed_buffer_pool<1024, 2> pool;
  test_memory mem(&pool);
  arena a(mem);
  void* p = a.allocate(100, 8);
  const arena::position m = a.mark();
  CHECK(a.shrink(p, 100, 10));
  (void)a.allocate(2000, 8); // a run after the mark
  CHECK_EQ(mem.live, 1u);
  a.rewind(m);
  CHECK_EQ(mem.live, 0u);
  CHECK_EQ(a.used(), 10u); // where the shrink left the page
  void* next = a.allocate(8, 8);
  CHECK_EQ(bytes(next), bytes(p) + 16); // 10 rounded up to 8
}

namespace {
// A heap of one block, handed out at the same address each time it is free: a block taken
// after another went back has its address, as a real heap's reuse gives.
struct one_block_heap {
  alignas(16) std::byte storage[8192];
  bool out = false;
  static void* take(void* ctx, std::size_t bytes, std::size_t) noexcept {
    auto* self = static_cast<one_block_heap*>(ctx);
    if (self->out || bytes > sizeof(self->storage))
      return nullptr;
    self->out = true;
    return self->storage;
  }
  static void give(void* ctx, void*, std::size_t, std::size_t) noexcept {
    static_cast<one_block_heap*>(ctx)->out = false;
  }
};

// Rewinds to a position whose newest block, a run, went back (by release or by a rewind to
// an earlier position) and was taken again at its address; the rewind must panic.
void rewind_past_reused_run(bool by_release) {
  vtr::fixed_buffer_pool<1024, 2> pool;
  one_block_heap heap;
  page_supply memory{
      .pages = &pool, .take = &one_block_heap::take, .give = &one_block_heap::give, .ctx = &heap};
  arena a(memory);
  (void)a.allocate(8, 8); // a page
  const arena::position early = a.mark();
  (void)a.allocate(5000, 8); // a run, the newest block
  const arena::position late = a.mark();
  if (by_release)
    a.release(); // the page to the pool, the run to the heap
  else
    a.rewind(early);
  (void)a.allocate(5000, 8); // the same address again
  if (a.mark().blocks != late.blocks)
    return; // not reused: no panic, and the case fails
  a.rewind(late);
}
} // namespace

TEST_CASE("arena: a position whose newest block went back panics even when a later block has "
          "its address") {
  CHECK(panics([] { rewind_past_reused_run(true); }));
  CHECK(panics([] { rewind_past_reused_run(false); }));
  CHECK(panics([] { // a heap page kept as the spare and taken again by the same arena
    test_memory mem(nullptr, 2048);
    mem.memory().keep_spare = true;
    arena a(mem);
    (void)a.allocate(10, 8);
    const arena::position m = a.mark();
    a.release(); // the page becomes the spare
    (void)a.allocate(10, 8);
    if (a.mark().blocks != m.blocks)
      return; // not the spare: no panic, and the case fails
    a.rewind(m);
  }));
}
