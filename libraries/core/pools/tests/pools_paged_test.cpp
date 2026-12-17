// paged_buffer_pool: growth by slabs, give-back with one spare, large buffers as slabs of
// their own, a refusing allocator, and the panics of a bad release; over the hosted pages,
// over a span provider and over a counting allocator that can refuse.
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {

// What the counting allocator saw: runs live, every take and give, and the refusals it is
// told to make.
struct ledger {
  std::size_t live = 0;       // runs taken and not given back
  std::size_t live_bytes = 0; // their bytes, as requested
  std::size_t takes = 0;
  std::size_t gives = 0;
  std::size_t refused = 0;
  bool refuse = false;            // refuse every take while set
  std::vector<std::size_t> sizes; // each take's size, in order
  std::vector<void*> runs;        // each take's address, in order
};

// An allocator over the hosted pages that records into a ledger and refuses on request.
struct counting {
  ledger* book;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    if (book->refuse) {
      ++book->refused;
      return nullptr;
    }
    void* p = vtr::alloc::pages::allocate(bytes, align);
    if (p != nullptr) {
      ++book->live;
      ++book->takes;
      book->live_bytes += bytes;
      book->sizes.push_back(bytes);
      book->runs.push_back(p);
    }
    return p;
  }
  void deallocate(void* p, std::size_t bytes, std::size_t align) noexcept {
    --book->live;
    ++book->gives;
    book->live_bytes -= bytes;
    vtr::alloc::pages::deallocate(p, bytes, align);
  }
};
static_assert(vtr::alloc::allocator<counting>);

// An allocator over a span_provider (a test's region, as a no-OS platform's provider is).
struct over_provider {
  vtr::alloc::span_provider* provider;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    auto got = provider->allocate(bytes, align);
    return got ? got->data() : nullptr;
  }
  void deallocate(void* p, std::size_t bytes, std::size_t align) noexcept {
    provider->deallocate({static_cast<std::byte*>(p), bytes}, align);
  }
};
static_assert(vtr::alloc::allocator<over_provider>);

using counted_pool = vtr::paged_buffer_pool<counting>;

// Ends a panics() child right after the step that should have panicked, so a later failure
// (the pool's destructor seeing a lease out) cannot stand in for it.
[[noreturn]] void survived() { vtr::testing::exit_child(0); }

// Takes `n` leases from `pool`, each REQUIRE'd.
template <class Pool>
std::vector<vtr::lease> take(Pool& pool, std::size_t n) {
  std::vector<vtr::lease> out;
  for (std::size_t i = 0; i < n; ++i) {
    out.push_back(pool.try_acquire());
    REQUIRE(out.back());
  }
  return out;
}

} // namespace

TEST_CASE("paged pools: a new pool holds nothing until the first acquire") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  CHECK_EQ(book.takes, 0u);
  CHECK_EQ(pool.count(), 0u);
  CHECK_EQ(pool.stats().reserved_bytes, 0u);
  auto a = pool.try_acquire();
  REQUIRE(a);
  CHECK_EQ(book.takes, 1u);
  CHECK_EQ(book.sizes[0], counted_pool::slab_bytes);
  CHECK_EQ(pool.count(), pool.buffers_per_slab());
  CHECK_EQ(a.capacity(), 2048u);
}

TEST_CASE("paged pools: a slab's buffers are aligned, spaced by the stride and inside it") {
  // 100 rounds to a stride of 128; for a stride of 320 the first estimate of the count is
  // one short of what fits.
  for (const std::uint32_t size : {100u, 320u}) {
    const std::size_t stride = (size + 63) / 64 * 64;
    ledger book;
    counted_pool pool(size, counting{&book});
    const std::uint32_t n = pool.buffers_per_slab();
    auto held = take(pool, n);
    CHECK_EQ(book.takes, 1u);
    std::byte* lowest = held[0].storage();
    std::byte* highest = held[0].storage();
    for (auto& lent : held) {
      CHECK_EQ(reinterpret_cast<std::uintptr_t>(lent.storage()) % 64, 0u);
      lowest = lent.storage() < lowest ? lent.storage() : lowest;
      highest = lent.storage() > highest ? lent.storage() : highest;
    }
    CHECK_EQ(static_cast<std::size_t>(highest - lowest), stride * (n - 1));
    // The slab is the run of slab_bytes holding them all: the header before, nothing past.
    const auto run = reinterpret_cast<std::uintptr_t>(book.runs[0]);
    const std::uintptr_t end = run + counted_pool::slab_bytes;
    CHECK(reinterpret_cast<std::uintptr_t>(highest) + stride <= end);
    // One buffer more would not fit: the count is the most that do.
    CHECK(reinterpret_cast<std::uintptr_t>(highest) + 2 * stride > end);
  }
}

TEST_CASE("paged pools: buffers up to large_stride share a slab; larger ones are alone") {
  ledger book;
  counted_pool shared(counted_pool::large_stride, counting{&book});
  counted_pool alone(counted_pool::large_stride + 1, counting{&book});
  CHECK_EQ(shared.buffers_per_slab(), 7u); // 8 would leave no room for the header
  CHECK_EQ(alone.buffers_per_slab(), 1u);
  auto s = shared.try_acquire();
  auto a = alone.try_acquire();
  REQUIRE(s && a);
  // A slab for the shared size; a record page for the large one's header, then its run of
  // exactly its stride.
  REQUIRE(book.sizes.size() == 3u);
  CHECK_EQ(book.sizes[0], counted_pool::slab_bytes);
  CHECK_EQ(book.sizes[1], counted_pool::record_page_bytes);
  CHECK_EQ(book.sizes[2], counted_pool::large_stride + 64);
}

TEST_CASE("paged pools: the pool grows past its first slab and gives the slab back") {
  ledger book;
  {
    counted_pool pool(2048, counting{&book});
    const std::uint32_t n = pool.buffers_per_slab();
    auto first = take(pool, n);
    CHECK_EQ(book.takes, 1u);
    auto second = take(pool, 1); // the first slab is full: a second is taken
    CHECK_EQ(book.takes, 2u);
    CHECK_EQ(pool.count(), 2 * n);
    CHECK_EQ(pool.slabs().slabs, 2u);
    CHECK_EQ(pool.stats().reserved_bytes, std::size_t{2048} * 2 * n);
    second.clear(); // the current slab is wholly free again
    CHECK_EQ(book.gives, 0u);
    first.clear(); // the first slab empties; the second's free buffers fill a slab
    CHECK_EQ(book.gives, 1u);
    CHECK_EQ(book.live, 1u);
    CHECK_EQ(pool.count(), n);
    CHECK_EQ(pool.slabs().given_back, 1u);
    CHECK_EQ(pool.stats().live_bytes, 0u);
    CHECK_EQ(pool.stats().cached_bytes, std::size_t{2048} * n);
  }
  CHECK_EQ(book.live, 0u); // the destructor gave the rest back
}

TEST_CASE("paged pools: an emptied slab is kept as the one spare when the others are short") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  const std::uint32_t n = pool.buffers_per_slab();
  auto first = take(pool, n);
  auto second = take(pool, n); // two full slabs; the second is current
  CHECK_EQ(book.takes, 2u);
  first.clear(); // the second slab has no free buffer: the first stays, as the spare
  CHECK_EQ(book.gives, 0u);
  CHECK_EQ(pool.count(), 2 * n);
  second.pop_back(); // a release into the current slab: still short of a slab's worth
  CHECK_EQ(book.gives, 0u);
  second.clear(); // the current slab empties too: now the spare goes
  CHECK_EQ(book.gives, 1u);
  CHECK_EQ(pool.count(), n);
  CHECK_EQ(pool.available(), n);
}

TEST_CASE("paged pools: a spare that becomes current again is not given back as the spare") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  const std::uint32_t n = pool.buffers_per_slab();
  auto first = take(pool, n);
  auto second = take(pool, n);
  auto third = take(pool, n); // three full slabs; the third current
  second[0].reset();          // the second slab is partial
  first.clear();              // the first is wholly free, and kept: the others are short
  CHECK_EQ(book.gives, 0u);
  auto again = take(pool, 1); // the third is full: the first, the newest partial, serves
  again.clear();              // back into the current slab, the first
  third.resize(1);            // the third slab: all free but one
  // The other free buffers fill a slab now; the first is current, so nothing goes back.
  auto once = take(pool, 1);
  once.clear();
  CHECK_EQ(book.gives, 0u);
  CHECK_EQ(pool.slabs().slabs, 3u);
  CHECK_EQ(pool.count(), 3 * n);
  CHECK(pool.owns(take(pool, 1)[0].storage()));
}

TEST_CASE("paged pools: an acquire takes a slab with free buffers before a new one") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  const std::uint32_t n = pool.buffers_per_slab();
  auto first = take(pool, n);
  auto second = take(pool, n);
  std::byte* back = first[3].storage();
  first[3].reset();           // the first slab has one free buffer again
  auto third = take(pool, 1); // the second slab is full: the first serves
  CHECK(third[0].storage() == back);
  CHECK_EQ(book.takes, 2u);
  auto fourth = take(pool, 1); // both full now
  CHECK_EQ(book.takes, 3u);
}

TEST_CASE("paged pools: a refusing allocator is an empty lease, counted, then recovery") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  const std::uint32_t n = pool.buffers_per_slab();
  auto held = take(pool, n);
  book.refuse = true;
  auto refused = pool.try_acquire();
  CHECK(!refused);
  CHECK_EQ(pool.stats().acquire_failures, 1u);
  CHECK_EQ(pool.slabs().refusals, 1u);
  CHECK_EQ(book.refused, 1u);
  CHECK_EQ(pool.count(), n);
  held.pop_back(); // a released buffer serves without the allocator
  auto again = pool.try_acquire();
  CHECK(again);
  CHECK_EQ(pool.stats().acquire_failures, 1u);
  book.refuse = false;
  auto grown = pool.try_acquire();
  CHECK(grown);
  CHECK_EQ(book.takes, 2u);
}

TEST_CASE("paged pools: a refused record page or large run is an empty lease and leaks nothing") {
  ledger book;
  constexpr std::uint32_t size = 16 * 1024;
  {
    counted_pool pool(size, counting{&book});
    book.refuse = true; // the record page is refused
    CHECK(!pool.try_acquire());
    CHECK_EQ(pool.slabs().refusals, 1u);
    book.refuse = false;
    auto a = pool.try_acquire(); // a record page, then a run
    REQUIRE(a);
    CHECK_EQ(book.live, 2u);
  }
  CHECK_EQ(book.live, 0u);
}

namespace {
// An allocator over the hosted pages that refuses every run of `refused` bytes: the record
// page is granted and the large run refused.
struct refuses_size {
  std::size_t refused;
  ledger* book;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    return bytes == refused ? nullptr : counting{book}.allocate(bytes, align);
  }
  void deallocate(void* p, std::size_t bytes, std::size_t align) noexcept {
    counting{book}.deallocate(p, bytes, align);
  }
};
} // namespace

TEST_CASE("paged pools: a refused large run gives its record back") {
  ledger book;
  constexpr std::uint32_t size = 16 * 1024;
  {
    vtr::paged_buffer_pool<refuses_size> pool(size, refuses_size{size, &book});
    CHECK(!pool.try_acquire());
    CHECK_EQ(pool.slabs().refusals, 1u);
    CHECK_EQ(book.takes, 1u); // the record page, given back with its only record
    CHECK_EQ(book.live, 0u);
  }
  CHECK_EQ(book.live, 0u);
}

TEST_CASE("paged pools: large buffers cost their stride and go back with one spare") {
  ledger book;
  constexpr std::uint32_t size = 128 * 1024;
  counted_pool pool(size, counting{&book});
  auto held = take(pool, 4);
  CHECK_EQ(pool.slabs().slabs, 4u);
  CHECK_EQ(book.live, 5u); // four runs and one record page
  CHECK_EQ(book.live_bytes, std::size_t{4} * size + counted_pool::record_page_bytes);
  held.clear();
  // The last slab taken is current; of the other three the first emptied is kept while no
  // other buffer is free, then given back with the rest.
  CHECK_EQ(pool.slabs().slabs, 1u);
  CHECK_EQ(book.live, 2u);
  CHECK_EQ(pool.count(), 1u);
}

TEST_CASE("paged pools: records span several record pages and their pages go back") {
  ledger book;
  constexpr std::uint32_t size = counted_pool::large_stride + 64;
  {
    counted_pool pool(size, counting{&book});
    // Two record pages' worth of large buffers: both pages full.
    auto held = take(pool, 144);
    CHECK_EQ(book.live, 146u);
    held[0].reset(); // kept as the spare
    held[1].reset(); // given back: its record returns to the first page, open again
    CHECK_EQ(book.live, 145u);
    const std::size_t takes = book.takes;
    held[0] = pool.try_acquire(); // the spare
    held[1] = pool.try_acquire(); // a new run, its record from the first page
    REQUIRE(held[0] && held[1]);
    CHECK_EQ(book.takes, takes + 1);
    held.clear();
    CHECK_EQ(book.live, 2u); // one run and its record page
  }
  CHECK_EQ(book.live, 0u);
}

TEST_CASE("paged pools: over the hosted pages, growth and give-back") {
  vtr::paged_buffer_pool<> pool(2048);
  const std::uint32_t n = pool.buffers_per_slab();
  auto first = take(pool, n);
  auto second = take(pool, n);
  CHECK_EQ(pool.slabs().slabs, 2u);
  std::memset(first[0].storage(), 0xab, 2048); // the memory is the caller's to write
  first.clear();
  second.clear();
  CHECK_EQ(pool.slabs().slabs, 1u);
  CHECK_EQ(pool.slabs().given_back, 1u);
  vtr::paged_buffer_pool<> large(128 * 1024);
  auto big = take(large, 3);
  big.clear();
  CHECK_EQ(large.slabs().slabs, 1u);
}

TEST_CASE("paged pools: over a span provider, growth and give-back") {
  std::vector<std::byte> region(std::size_t{2} * 1024 * 1024);
  vtr::alloc::span_provider provider(region);
  {
    vtr::paged_buffer_pool<over_provider> pool(2048, over_provider{&provider});
    const std::uint32_t n = pool.buffers_per_slab();
    auto first = take(pool, n);
    auto second = take(pool, n);
    auto third = take(pool, 1);
    CHECK_EQ(provider.used(), 3 * vtr::paged_buffer_pool<over_provider>::slab_bytes);
    first.clear();  // kept as the spare: the third slab is short of a slab's worth
    second.clear(); // given back
    constexpr std::size_t slab = vtr::paged_buffer_pool<over_provider>::slab_bytes;
    CHECK_EQ(provider.used(), 2 * slab);
    vtr::paged_buffer_pool<over_provider> large(128 * 1024, over_provider{&provider});
    auto big = take(large, 2); // two runs of exactly 128 KiB and a record page
    CHECK_EQ(provider.used(), 2 * slab + std::size_t{2} * 128 * 1024 + 4096);
    big.clear();
  }
  CHECK_EQ(provider.used(), 0u);
}

TEST_CASE("paged pools: leases taken through buffer_pool& detach and release as the arena does") {
  ledger book;
  counted_pool pool(4096, counting{&book});
  vtr::buffer_pool& base = pool;
  const std::uint32_t n = pool.buffers_per_slab();
  std::vector<vtr::lease::raw> raws;
  for (std::uint32_t i = 0; i < n + 1; ++i) {
    vtr::lease lent = base.try_acquire();
    REQUIRE(lent);
    CHECK_EQ(base.buffer_size(), 4096u);
    raws.push_back(lent.detach());
  }
  CHECK_EQ(book.takes, 2u);
  for (auto& r : raws)
    r.release(r.ctx, r.storage);
  CHECK_EQ(base.stats().live_bytes, 0u);
  CHECK_EQ(book.live, 1u);
}

TEST_CASE("paged pools: owns() is true for the pool's buffers in every slab only") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  counted_pool other(2048, counting{&book});
  const std::uint32_t n = pool.buffers_per_slab();
  auto first = take(pool, n);
  auto second = take(pool, n);
  auto third = take(pool, 2);
  first[1].reset(); // the first slab is partial, the second full, the third current
  auto foreign = other.try_acquire();
  CHECK(pool.owns(first[0].storage()));
  CHECK(pool.owns(second[0].storage()));
  CHECK(pool.owns(third[0].storage() + 2047));
  CHECK(!pool.owns(foreign.storage()));
  std::byte local{};
  CHECK(!pool.owns(&local));
  CHECK(!static_cast<vtr::buffer_pool&>(pool).owns(first[0].storage()));
}

TEST_CASE("paged pools: releasing a buffer twice panics, small or large") {
  for (std::uint32_t size : {2048u, 128u * 1024}) {
    CHECK(vtr::testing::panics([size] {
      vtr::paged_buffer_pool<> pool(size);
      auto keep = pool.try_acquire(); // the slab stays current and held
      auto r = pool.try_acquire().detach();
      r.release(r.ctx, r.storage);
      r.release(r.ctx, r.storage); // panics
      survived();
    }));
  }
}

TEST_CASE("paged pools: releasing a foreign or misaligned pointer panics") {
  for (std::uint32_t size : {2048u, 128u * 1024}) {
    CHECK(vtr::testing::panics([size] {
      vtr::paged_buffer_pool<> pool(size);
      auto r = pool.try_acquire().detach();
      std::byte local[64];
      r.release(r.ctx, local); // below or above the slab's buffers
      survived();
    }));
    CHECK(vtr::testing::panics([size] {
      vtr::paged_buffer_pool<> pool(size);
      auto r = pool.try_acquire().detach();
      r.release(r.ctx, r.storage + 64);
      survived();
    }));
    CHECK(vtr::testing::panics([size] {
      vtr::paged_buffer_pool<> pool(size);
      vtr::paged_buffer_pool<> other(size);
      auto r = pool.try_acquire().detach();
      auto o = other.try_acquire().detach();
      r.release(r.ctx, o.storage); // another pool's buffer, with this one's slab
      survived();
    }));
  }
}

TEST_CASE("paged pools: a release past the slab's last buffer panics") {
  CHECK(vtr::testing::panics([] {
    vtr::paged_buffer_pool<> pool(2048);
    auto r = pool.try_acquire().detach();
    // A pointer aligned to the stride, far past the slab's last buffer, whose state byte
    // (counted from the slab's first) would land in the leased first buffer: filled with the
    // leased state's value, only the range check refuses it.
    for (std::size_t i = 0; i < 2048; ++i)
      r.storage[i] = std::byte{0x1e};
    r.release(r.ctx, r.storage + std::size_t{2048} * 200);
    survived();
  }));
}

TEST_CASE("paged pools: destroying a pool with leases out panics") {
  CHECK(vtr::testing::panics([] {
    auto pool = std::make_unique<vtr::paged_buffer_pool<>>(2048);
    auto r = pool->try_acquire().detach();
    (void)r;
    pool.reset(); // panics
    survived();
  }));
}

TEST_CASE("paged pools: a buffer size of zero panics") {
  CHECK(vtr::testing::panics([] {
    vtr::paged_buffer_pool<> pool(0);
    survived();
  }));
}

TEST_CASE("paged pools: the destructor gives back the spare when no slab is current") {
  ledger book;
  {
    counted_pool pool(2048, counting{&book});
    auto held = take(pool, pool.buffers_per_slab());
    book.refuse = true;
    CHECK(!pool.try_acquire()); // the full slab leaves current; no other is taken
    held.clear();               // the slab empties with nothing else free: the spare
    CHECK_EQ(book.gives, 0u);
    CHECK_EQ(pool.slabs().slabs, 1u);
  }
  CHECK_EQ(book.live, 0u);
}
