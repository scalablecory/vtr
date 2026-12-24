// The default pool gives its per-CPU chunks back (decision 0113): the carver's counted
// chunks (detail/chunk_carver.hpp: the spare, the give-back, the current chunk kept), and
// default_pool over them, its own frees and frees on another thread, with the system
// pages' gauge. The threaded cases run under TSan and ASan in their presets.
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/detail/chunk_carver.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/testing/testing.hpp>

#include <atomic>
#include <cstring>
#include <mutex>
#include <new>
#include <thread>
#include <vector>

using namespace vtr::alloc;

namespace {

// A source of aligned blocks that counts what is out.
struct aligned_source {
  long* out;
  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    const std::size_t a = resolve_alignment(n, align);
    void* p = ::operator new(n, std::align_val_t{a}, std::nothrow);
    if (p)
      ++*out;
    return p;
  }
  void deallocate(void* p, std::size_t n, std::size_t align = natural) noexcept {
    --*out;
    ::operator delete(p, std::align_val_t{resolve_alignment(n, align)});
  }
};

constexpr std::size_t chunk = 8192;
using counted = pool_detail::chunk_carver<aligned_source, local>;

std::uintptr_t chunk_of(const void* p) {
  return reinterpret_cast<std::uintptr_t>(p) & ~std::uintptr_t{chunk - 1};
}

// Blocks of `bytes` from `a` until it has carved from `chunks` chunks; the last block
// opens the last one, so every chunk before it is full and not current.
std::vector<void*> fill_chunks(counted& a, std::size_t bytes, std::size_t chunks) {
  std::vector<void*> blocks;
  std::size_t seen = 0;
  std::uintptr_t last = 0;
  for (;;) {
    void* p = a.allocate(bytes);
    REQUIRE(p);
    if (chunk_of(p) != last) {
      last = chunk_of(p);
      if (++seen > chunks)
        return blocks; // p, the first block of the chunk after, is left out
    }
    blocks.push_back(p);
  }
}

// The blocks of `blocks` in the chunk holding `in`, counted back; true when the last of them
// emptied the chunk.
bool free_chunk(const std::vector<void*>& blocks, const void* in) {
  bool emptied = false;
  for (void* p : blocks)
    if (chunk_of(p) == chunk_of(in))
      emptied = counted::count_freed<chunk>(p);
  return emptied;
}

// A bucket no other case here uses, per case, so the free lists start empty of it.
constexpr std::size_t own_size = 1792;
constexpr std::size_t remote_size = 1536;
constexpr std::size_t traded_size = 1280;
constexpr std::size_t merged_size = 2560;
constexpr std::size_t tail_size = 3072;
constexpr std::size_t move_on_size = 3584;
constexpr std::size_t spare_size = 2048;

// How many blocks of `bytes` fill `chunks` of the default pool's chunks.
constexpr std::size_t blocks_for(std::size_t bytes, std::size_t chunks) {
  return chunks * (VTR_ALLOC_CPU_CHUNK_BYTES / bytes);
}

} // namespace

// ------------------------------------------------------------------- the counted carver

TEST_CASE("giveback: an emptied chunk becomes the spare, the next goes back to the source") {
  long out = 0;
  int owner = 0;
  counted a(aligned_source{&out}, {.chunk_bytes = chunk, .aligned_chunks = true, .owner = &owner});
  const std::vector<void*> blocks = fill_chunks(a, 512, 3); // chunks A, B, C; a fourth is current
  const std::size_t held = a.chunks();
  CHECK_EQ(held, 4u);
  CHECK_EQ(out, 4);
  const void* first = blocks.front();
  CHECK_EQ(counted::carved_blocks<chunk>(first), counted::live_blocks<chunk>(first));
  CHECK(free_chunk(blocks, first));
  CHECK(a.keep<chunk>(first)); // A is the spare
  CHECK(a.keep<chunk>(first)); // and stays so
  const void* second = blocks[blocks.size() / 2];
  const void* third = blocks.back();
  REQUIRE(chunk_of(second) != chunk_of(first));
  REQUIRE(chunk_of(third) != chunk_of(second));
  CHECK(free_chunk(blocks, second));
  CHECK(!a.keep<chunk>(second)); // the spare is held and empty: B goes back
  a.give_back<chunk>(second);
  CHECK_EQ(a.chunks(), held - 1);
  CHECK_EQ(a.given_back(), 1u);
  CHECK_EQ(out, 3);
  // A block of A out again: A is no longer an empty spare, so C takes its place.
  counted::count_taken<chunk>(first);
  CHECK(free_chunk(blocks, third));
  CHECK(a.keep<chunk>(third));
  CHECK_EQ(a.given_back(), 1u);
  // A empties again while C is the empty spare: A goes back.
  CHECK(counted::count_freed<chunk>(first));
  CHECK(!a.keep<chunk>(first));
  a.give_back<chunk>(first);
  CHECK_EQ(a.chunks(), held - 2);
  CHECK_EQ(out, 2);
}

TEST_CASE("giveback: the current chunk counts one more, until the bump moves on") {
  long out = 0;
  counted a(aligned_source{&out}, {.chunk_bytes = chunk, .aligned_chunks = true});
  void* p = a.allocate(512);
  REQUIRE(p);
  CHECK_EQ(counted::live_blocks<chunk>(p), 2u);
  CHECK(!counted::count_freed<chunk>(p)); // the current chunk never reads empty
  CHECK(a.current_chunk() == reinterpret_cast<const void*>(chunk_of(p)));
  void* q = a.allocate(512);
  while (chunk_of(q) == chunk_of(p)) {
    CHECK(!counted::count_freed<chunk>(q));
    q = a.allocate(512);
    REQUIRE(q);
  }
  CHECK_EQ(counted::live_blocks<chunk>(p), 0u); // moved on: p's chunk is empty
  CHECK_EQ(counted::live_blocks<chunk>(q), 2u);
}

TEST_CASE("giveback: a chunk with a block out does not report empty") {
  long out = 0;
  counted a(aligned_source{&out}, {.chunk_bytes = chunk, .aligned_chunks = true});
  const std::vector<void*> blocks = fill_chunks(a, 512, 1);
  const void* first = blocks.front();
  const std::size_t carved = counted::carved_blocks<chunk>(first);
  CHECK_EQ(carved, blocks.size());
  for (std::size_t i = 0; i + 1 < blocks.size(); ++i)
    CHECK(!counted::count_freed<chunk>(blocks[i]));
  CHECK_EQ(counted::live_blocks<chunk>(first), 1u);
  counted::count_taken<chunk>(blocks[0]); // one back out again
  CHECK(!counted::count_freed<chunk>(blocks.back()));
  CHECK(counted::count_freed<chunk>(blocks[0]));
}

// ------------------------------------------------------------------- the default pool

TEST_CASE("giveback: the default pool grows, empties and gives its chunks back") {
  const default_pool::chunk_counts before = default_pool::chunks();
  std::vector<void*> blocks;
  for (std::size_t i = 0; i < blocks_for(own_size, 6); ++i) {
    void* p = default_pool::allocate(own_size);
    REQUIRE(p);
    std::memset(p, 0x5a, own_size);
    blocks.push_back(p);
  }
  const default_pool::chunk_counts peak = default_pool::chunks();
  CHECK(peak.held >= before.held + 5);
#if VTR_ALLOC_PAGE_CHUNK_BYTES > 0 && !VTR_ALLOC_PAGES_FROM_NEW
  const page_gauge peak_pages = system_pages_gauge();
#endif
  for (void* p : blocks)
    default_pool::deallocate(p, own_size);
  const default_pool::chunk_counts after = default_pool::chunks();
  // What is left: the chunks that held anything before, the current chunk and one spare.
  CHECK(after.held <= before.held + 2);
  CHECK(after.given_back >= before.given_back + 4);
  CHECK_EQ(after.given_back - before.given_back, peak.held - after.held);
#if VTR_ALLOC_PAGE_CHUNK_BYTES > 0 && !VTR_ALLOC_PAGES_FROM_NEW
  const page_gauge after_pages = system_pages_gauge();
  CHECK_EQ(peak_pages.held - after_pages.held,
           (after.given_back - before.given_back) * (VTR_ALLOC_CPU_CHUNK_BYTES / page_bytes));
#endif
  // The pool serves again from what it kept, then grows again.
  blocks.clear();
  for (std::size_t i = 0; i < blocks_for(own_size, 3); ++i) {
    void* p = default_pool::allocate(own_size);
    REQUIRE(p);
    std::memset(p, 0xa5, own_size);
    blocks.push_back(p);
  }
  for (void* p : blocks)
    default_pool::deallocate(p, own_size);
  CHECK(default_pool::chunks().held <= before.held + 2);
}

TEST_CASE("giveback: the default pool counts each block it carves and the largest carved") {
  // A thread of its own, so its state's free lists hold no block of the bucket yet (a new
  // state, or one an exited thread left that never used this size).
  constexpr std::size_t size = default_pool::max_bucketed;
  pool_stats first{}, carved{}, reused{};
  void* block = nullptr;
  void* again = nullptr;
  std::thread([&] {
    first = default_pool::stats();
    block = default_pool::allocate(size);
    carved = default_pool::stats();
    default_pool::deallocate(block, size);
    again = default_pool::allocate(size); // from the free list: nothing carved
    reused = default_pool::stats();
    default_pool::deallocate(again, size);
  }).join();
  REQUIRE(block != nullptr);
  CHECK(again == block);
  CHECK_EQ(carved.carved, first.carved + 1);
  CHECK_EQ(carved.largest, first.largest > size ? first.largest : std::uint64_t{size});
  CHECK_EQ(reused.carved, carved.carved);
  CHECK_EQ(reused.allocations, carved.allocations + 1);
}

TEST_CASE("giveback: a chunk freed on another thread goes back only after its owner merges") {
  std::thread([] {
    std::vector<void*> blocks;
    for (std::size_t i = 0; i < blocks_for(remote_size, 4); ++i) {
      void* p = default_pool::allocate(remote_size);
      REQUIRE(p);
      blocks.push_back(p);
    }
    default_pool::collect();
    const default_pool::chunk_counts peak = default_pool::chunks();
    // All but the last few go to this thread's inbox from another thread.
    const std::size_t kept = 8;
    std::vector<void*> sent(blocks.begin(), blocks.end() - kept);
    std::thread([&sent] {
      for (void* p : sent)
        default_pool::deallocate(p, remote_size);
    }).join();
    // In flight: in the inbox, still counted out; no chunk of them has gone back, and the
    // blocks are still this thread's memory.
    CHECK_EQ(default_pool::chunks().held, peak.held);
    CHECK_EQ(default_pool::chunks().given_back, peak.given_back);
    CHECK_EQ(default_pool::collect(), sent.size());
    const default_pool::chunk_counts merged = default_pool::chunks();
    CHECK(merged.given_back >= peak.given_back + 1);
    CHECK_EQ(merged.given_back - peak.given_back, peak.held - merged.held);
    for (auto it = blocks.end() - kept; it != blocks.end(); ++it)
      default_pool::deallocate(*it, remote_size);
  }).join();
}

TEST_CASE("giveback: a block taken from a merged inbox counts out again") {
  std::thread([] {
    void* blocks[3];
    for (void*& p : blocks)
      p = default_pool::allocate(merged_size);
    const auto out = [&] {
      return detail::cpu_carver::live_blocks<VTR_ALLOC_CPU_CHUNK_BYTES>(blocks[0]);
    };
    const std::size_t before = out();
    std::thread([&blocks] {
      for (void* p : blocks)
        default_pool::deallocate(p, merged_size);
    }).join();
    CHECK_EQ(out(), before);
    void* again = default_pool::allocate(merged_size); // merges the three, and takes one
    CHECK_EQ(out(), before - 2);
    default_pool::deallocate(again, merged_size);
    CHECK_EQ(out(), before - 3);
  }).join();
}

TEST_CASE("giveback: a current chunk left empty is recycled when the carver moves on") {
  std::thread([] {
    const auto chunk_at = [](const void* p) {
      return reinterpret_cast<std::uintptr_t>(p) & ~std::uintptr_t{VTR_ALLOC_CPU_CHUNK_BYTES - 1};
    };
    // An empty spare held first: chunks of spare_size blocks filled and emptied.
    std::vector<void*> spare;
    for (std::size_t i = 0; i < blocks_for(spare_size, 3); ++i) {
      spare.push_back(default_pool::allocate(spare_size));
      REQUIRE(spare.back());
    }
    for (void* q : spare)
      default_pool::deallocate(q, spare_size);
    // Carve tail_size blocks until one opens a fresh chunk N (its bump at 0).
    std::vector<void*> before_n;
    void* p = default_pool::allocate(tail_size);
    REQUIRE(p);
    const std::uintptr_t start = chunk_at(p);
    while (chunk_at(p) == start) {
      before_n.push_back(p);
      p = default_pool::allocate(tail_size);
      REQUIRE(p);
    }
    const std::uintptr_t n = chunk_at(p);
    // Fill N with as many as fit: its tail is then too short for a block of either size.
    constexpr std::size_t fit =
        (VTR_ALLOC_CPU_CHUNK_BYTES - detail::cpu_carver::header_bytes) / tail_size;
    static_assert((VTR_ALLOC_CPU_CHUNK_BYTES - detail::cpu_carver::header_bytes) % tail_size <
                  move_on_size);
    std::vector<void*> in_n{p};
    while (in_n.size() < fit) {
      in_n.push_back(default_pool::allocate(tail_size));
      REQUIRE(in_n.back());
      REQUIRE(chunk_at(in_n.back()) == n);
    }
    // N empties while it is current: kept, its blocks on the free list.
    const default_pool::chunk_counts full = default_pool::chunks();
    for (void* q : in_n)
      default_pool::deallocate(q, tail_size);
    CHECK_EQ(default_pool::chunks().held, full.held);
    CHECK_EQ(default_pool::chunks().given_back, full.given_back);
    // A block that does not fit N's tail moves the bump on to a new chunk: N is empty, and
    // with an empty spare held it goes back, its blocks off the free list.
    void* other = default_pool::allocate(move_on_size);
    REQUIRE(other);
    CHECK(chunk_at(other) != n);
    CHECK_EQ(default_pool::chunks().given_back, full.given_back + 1);
    CHECK_EQ(default_pool::chunks().held, full.held);
    void* again = default_pool::allocate(tail_size);
    REQUIRE(again);
    CHECK(chunk_at(again) != n);
    default_pool::deallocate(again, tail_size);
    default_pool::deallocate(other, move_on_size);
    for (void* q : before_n)
      default_pool::deallocate(q, tail_size);
  }).join();
}

TEST_CASE("giveback: threads trading blocks while chunks go back hand out no byte twice") {
  // One thread allocates and stamps blocks, another frees them (remote frees into the
  // first's inbox), while the first keeps merging: chunks empty and go back throughout.
  constexpr std::size_t rounds = 6;
  std::mutex lock;
  std::vector<void*> handed;
  bool done = false;
  std::atomic<std::size_t> freed{0};
  std::size_t given_back = 0;
  const auto stamp = [](std::size_t i) { return static_cast<unsigned char>(i % 251 + 1); };
  std::thread owner([&] {
    const default_pool::chunk_counts before = default_pool::chunks();
    for (std::size_t round = 0; round < rounds; ++round) {
      std::vector<void*> mine;
      for (std::size_t i = 0; i < blocks_for(traded_size, 3); ++i) {
        void* block = default_pool::allocate(traded_size);
        REQUIRE(block);
        std::memset(block, stamp(i), traded_size);
        mine.push_back(block);
      }
      // Two live blocks sharing a byte would show the later one's stamp in the earlier.
      for (std::size_t i = 0; i < mine.size(); ++i) {
        const auto* bytes = static_cast<const unsigned char*>(mine[i]);
        CHECK_EQ(bytes[0], stamp(i));
        CHECK_EQ(bytes[traded_size - 1], stamp(i));
      }
      {
        std::lock_guard g(lock);
        handed.insert(handed.end(), mine.begin(), mine.end());
      }
      default_pool::collect();
    }
    {
      std::lock_guard g(lock);
      done = true;
    }
    while (freed.load() < rounds * blocks_for(traded_size, 3))
      std::this_thread::yield();
    default_pool::collect();
    given_back = default_pool::chunks().given_back - before.given_back;
  });
  std::thread freer([&] {
    for (;;) {
      std::vector<void*> take;
      {
        std::lock_guard g(lock);
        take.swap(handed);
        if (take.empty() && done)
          return;
      }
      for (void* p : take)
        default_pool::deallocate(p, traded_size);
      freed += take.size();
      if (take.empty())
        std::this_thread::yield();
    }
  });
  owner.join();
  freer.join();
  CHECK(given_back >= 1u);
}
