#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/allocators/testing/provider_contract.hpp>
#include <vtr/testing/testing.hpp>

#include <new>
#include <random>
#include <vector>
#include <vtr/testing/panics.hpp>

using namespace vtr::alloc;
using vtr::testing::panics;

namespace {
// span_provider's shape, but a deallocate() that may throw: not a provider (decision 0096
// item 15), so provider_contract refuses it at compile time.
struct throwing_deallocate {
  std::expected<std::span<std::byte>, alloc_error> allocate(std::size_t, std::size_t) noexcept {
    return std::unexpected(alloc_error::out_of_memory);
  }
  void deallocate(std::span<std::byte>, std::size_t) {}
  [[nodiscard]] std::size_t page_size() const noexcept { return 4096; }
};

// `Size` bytes aligned to `Align`, from the heap: Windows aligns a program's own objects to
// no more than a 4096-byte page.
template <std::size_t Size, std::size_t Align>
struct aligned_bytes {
  aligned_bytes() : data(static_cast<std::byte*>(::operator new(Size, std::align_val_t{Align}))) {}
  ~aligned_bytes() { ::operator delete(data, std::align_val_t{Align}); }
  aligned_bytes(const aligned_bytes&) = delete;
  aligned_bytes& operator=(const aligned_bytes&) = delete;
  std::span<std::byte> span() const noexcept { return {data, Size}; }
  std::byte* data;
};
} // namespace

TEST_CASE("allocators: a provider whose deallocate may throw is not a memory_provider") {
  // At run time, so a mutation of the concept is killed rather than failing the build.
  CHECK(!memory_provider<throwing_deallocate>);
  CHECK(memory_provider<span_provider>);
}

TEST_CASE("allocators: span provider passes the provider contract") {
  alignas(4096) static std::byte mem[64 * 1024];
  span_provider p(mem);
  auto r = testing::provider_contract(p);
  if (r.failure)
    vtr::testing::write(r.failure);
  CHECK(r.failure == nullptr);
}

TEST_CASE("allocators: region provider passes the provider contract and uses every region") {
  alignas(4096) static std::byte big[64 * 1024], small[16 * 1024], tiny[4096];
  region_provider<2> p;
  CHECK(p.add(big));
  CHECK(p.add(small));
  CHECK(!p.add(tiny)); // full: the span is not used
  CHECK_EQ(p.regions(), 2u);
  CHECK_EQ(p.capacity(), sizeof big + sizeof small);
  auto r = testing::provider_contract(p);
  if (r.failure)
    vtr::testing::write(r.failure);
  CHECK(r.failure == nullptr);
  // First fit in the order added; an allocation that fits only the second region gets it,
  // and one that fits neither (nothing spans two) fails.
  auto a = p.allocate(60 * 1024, 4096);
  REQUIRE(a.has_value());
  CHECK(a->data() == big);
  auto b = p.allocate(12 * 1024, 4096);
  REQUIRE(b.has_value());
  CHECK(b->data() == small);
  CHECK(p.allocate(8 * 1024, 4096).error() == alloc_error::out_of_memory);
  CHECK(p.allocate(4 * 1024, 4096).has_value()); // the rest of `big`
  // Freeing the last allocation of a region gives it back to that region.
  p.deallocate(*b, 4096);
  CHECK(p.allocate(16 * 1024, 4096).has_value());
  CHECK_EQ(p.used(), sizeof big + sizeof small);
}

TEST_CASE("allocators: span provider takes a chunk freed out of order back first") {
  alignas(4096) static std::byte mem[8 * 4096];
  span_provider p(mem);
  auto a = p.allocate(100, 8);
  auto b = p.allocate(4096, 4096);
  auto c = p.allocate(4096, 4096);
  REQUIRE((a && b && c));
  CHECK_EQ(p.used(), 3u * 4096); // 100 bytes occupy a whole chunk
  CHECK(b->data() == a->data() + 4096);
  p.deallocate(*b, 4096); // not the most recent: onto the free list
  CHECK_EQ(p.used(), 2u * 4096);
  auto d = p.allocate(64, 64);
  REQUIRE(d.has_value());
  CHECK(d->data() == b->data());
  CHECK_EQ(d->size(), 64u);
  // A run never comes from the free list, even with a chunk on it: from the bump.
  p.deallocate(*a, 8);
  auto run = p.allocate(2 * 4096, 4096);
  REQUIRE(run.has_value());
  CHECK(run->data() == c->data() + 4096);
  auto e = p.allocate(4096, 4096);
  REQUIRE(e.has_value());
  CHECK(e->data() == a->data());
}

TEST_CASE("allocators: span provider puts the chunks an alignment skips on the free list") {
  const aligned_bytes<8 * 4096, 16384> bytes;
  std::byte* const mem = bytes.data;
  span_provider p(bytes.span());
  auto first = p.allocate(4096, 4096);
  auto aligned = p.allocate(4096, 16384);
  REQUIRE((first && aligned));
  CHECK(aligned->data() == mem + 16384);
  CHECK_EQ(p.used(), 2u * 4096);
  // The three skipped chunks come back, most recently pushed first, before the bump.
  std::byte* skipped[3];
  for (auto*& s : skipped) {
    auto one = p.allocate(4096, 4096);
    REQUIRE(one.has_value());
    s = one->data();
  }
  CHECK(skipped[0] == mem + 3 * 4096);
  CHECK(skipped[1] == mem + 2 * 4096);
  CHECK(skipped[2] == mem + 4096);
  auto next = p.allocate(4096, 4096);
  REQUIRE(next.has_value());
  CHECK(next->data() == mem + 5 * 4096);
  // Not from the free list: aligned past a chunk.
  p.deallocate({skipped[0], 4096}, 4096);
  auto big_align = p.allocate(4096, 8192);
  REQUIRE(big_align.has_value());
  CHECK(big_align->data() == mem + 6 * 4096);
}

TEST_CASE("allocators: span provider lowers its bump over chunks freed below it") {
  alignas(4096) static std::byte mem[4 * 4096];
  span_provider p(mem);
  auto huge = p.allocate(SIZE_MAX, 1); // its rounding to a chunk would wrap to zero
  REQUIRE(!huge.has_value());
  CHECK(huge.error() == alloc_error::out_of_memory);
  auto run = p.allocate(4 * 4096, 4096);
  REQUIRE(run.has_value());
  CHECK(p.allocate(1, 1).error() == alloc_error::out_of_memory);
  // Freed from the lowest: three chunks on the free list, then the last one, at the bump,
  // takes them all off it. The whole span serves one run again.
  for (std::size_t i = 0; i < 4; ++i)
    p.deallocate(run->subspan(i * 4096, 4096), 4096);
  CHECK_EQ(p.used(), 0u);
  auto again = p.allocate(4 * 4096, 4096);
  REQUIRE(again.has_value());
  CHECK(again->data() == mem);
}

TEST_CASE("allocators: span provider trims its span to chunk boundaries") {
  const aligned_bytes<4 * 4096, 8192> bytes;
  std::byte* const mem = bytes.data;
  span_provider p(std::span<std::byte>(mem + 100, 3 * 4096), 4096, 4096);
  CHECK_EQ(p.capacity(), 2u * 4096);
  auto a = p.allocate(4096, 4096);
  REQUIRE(a.has_value());
  CHECK(a->data() == mem + 4096);
  span_provider chunked(bytes.span(), 4096, 8192);
  CHECK_EQ(chunked.chunk_size(), 8192u);
  CHECK_EQ(chunked.capacity(), bytes.span().size());
  auto b = chunked.allocate(4096, 4096);
  REQUIRE(b.has_value());
  CHECK_EQ(chunked.used(), 8192u);
  // Its whole chunk goes back: at the bump, so the bump drops to the span's start.
  chunked.deallocate(*b, 4096);
  CHECK(chunked.allocate(bytes.span().size(), 4096).has_value());
  CHECK(span_provider(std::span<std::byte>(mem + 1, 4096)).capacity() == 0);
  CHECK(!span_provider(std::span<std::byte>(mem + 1, 4096)).allocate(1, 1).has_value());
}

TEST_CASE("allocators: region provider takes a chunk back into the region it came from") {
  alignas(4096) static std::byte first[2 * 4096], second[2 * 4096];
  region_provider<2> p;
  CHECK(p.add(first));
  CHECK(p.add(second));
  auto a = p.allocate(4096, 4096);
  auto b = p.allocate(4096, 4096);
  auto c = p.allocate(4096, 4096);
  REQUIRE((a && b && c));
  CHECK(c->data() == second);
  p.deallocate(*a, 4096); // out of order, in the first region
  CHECK_EQ(p.used(), 2u * 4096);
  auto d = p.allocate(4096, 4096);
  REQUIRE(d.has_value());
  CHECK(d->data() == first);
}

TEST_CASE("allocators: region provider gives its regions its chunk size") {
  const aligned_bytes<4 * 8192, 8192> bytes;
  region_provider<1> p(4096, 8192);
  CHECK(p.add(bytes.span()));
  CHECK_EQ(p.chunk_size(), 8192u);
  auto a = p.allocate(4096, 4096);
  REQUIRE(a.has_value());
  CHECK_EQ(p.used(), 8192u);
  p.deallocate(*a, 4096);
  auto r = testing::provider_contract(p);
  if (r.failure)
    vtr::testing::write(r.failure);
  CHECK(r.failure == nullptr);
}

TEST_CASE("allocators: span provider panics on memory it did not hand out") {
  alignas(4096) static std::byte mem[4 * 4096];
  CHECK(panics([] {
    span_provider p(mem);
    auto a = p.allocate(2 * 4096, 4096);
    p.deallocate(a->subspan(100, 64), 4096); // not on a chunk boundary
  }));
  CHECK(panics([] {
    span_provider p(mem);
    (void)p.allocate(4096, 4096);
    p.deallocate({mem + 2 * 4096, 4096}, 4096); // past the bump
  }));
  CHECK(panics([] {
    span_provider p(mem);
    (void)p.allocate(4096, 4096);
    p.deallocate({mem, 2 * 4096}, 4096); // starts below the bump, runs past it
  }));
  CHECK(panics([] {
    span_provider p(mem);
    p.deallocate(mem, 4096); // nothing handed out yet
  }));
  CHECK(panics([] {
    alignas(4096) static std::byte other[4096];
    span_provider p(mem);
    p.deallocate(other, 4096); // not from this span
  }));
  CHECK(panics([] { span_provider p(mem, 4096, 3000); })); // not a power of two
  // The same calls that are valid do not panic.
  CHECK(!panics([] {
    span_provider p(mem);
    auto a = p.allocate(2 * 4096, 4096);
    p.deallocate(a->subspan(4096, 4096), 4096);
  }));
}

TEST_CASE("allocators: a page size set names its sizes and the largest up to a limit") {
  constexpr page_size_set none;
  CHECK_EQ(none.smallest(), 0u);
  CHECK_EQ(none.largest(), 0u);
  CHECK_EQ(none.largest_up_to(SIZE_MAX), 0u);
  constexpr page_size_set sizes{4096, huge_page_2m, huge_page_1g};
  CHECK_EQ(sizes.smallest(), 4096u);
  CHECK_EQ(sizes.largest(), huge_page_1g);
  CHECK(sizes.contains(huge_page_2m));
  CHECK(!sizes.contains(8192));
  CHECK(!sizes.contains(4096 + huge_page_2m)); // two sizes, not one
  CHECK(!sizes.contains(0));
  CHECK_EQ(sizes.largest_up_to(0), 0u);
  CHECK_EQ(sizes.largest_up_to(4095), 0u);
  CHECK_EQ(sizes.largest_up_to(4096), 4096u);
  CHECK_EQ(sizes.largest_up_to(huge_page_2m - 1), 4096u);
  CHECK_EQ(sizes.largest_up_to(huge_page_2m), huge_page_2m);
  CHECK_EQ(sizes.largest_up_to(SIZE_MAX), huge_page_1g);
  CHECK(panics([] {
    page_size_set bad;
    bad.add(3 * 4096);
  }));
}

TEST_CASE("allocators: a provider without page sizes is not a paging_provider") {
  // At run time, as above. Each still is a memory_provider.
  CHECK(!paging_provider<span_provider>);
  CHECK(!paging_provider<region_provider<2>>);
  CHECK(paging_provider<mapped_provider<span_provider, page_size_set{4096}>>);
}

namespace {
// Memory for a paging_contract of 2 MiB pages, aligned to twice that.
class huge_region {
public:
  huge_region() : memory_(static_cast<std::byte*>(::operator new(bytes, align))) {}
  ~huge_region() { ::operator delete(memory_, align); }
  huge_region(const huge_region&) = delete;
  huge_region& operator=(const huge_region&) = delete;
  [[nodiscard]] std::span<std::byte> span() const { return {memory_, bytes}; }

private:
  static constexpr std::size_t bytes = 4 * huge_page_2m;
  static constexpr std::align_val_t align{2 * huge_page_2m};
  std::byte* memory_;
};

template <class P>
void passes_both_contracts(P& p) {
  const char* failure = testing::provider_contract(p).failure;
  if (!failure)
    failure = testing::paging_contract(p, huge_page_2m).failure;
  if (failure)
    vtr::testing::write(failure);
  CHECK(failure == nullptr);
}
} // namespace

TEST_CASE("allocators: a mapped provider passes both contracts with and without huge pages") {
  const huge_region memory;
  span_provider inner(memory.span());
  mapped_provider<span_provider, page_size_set{4096, huge_page_2m}> huge(inner);
  passes_both_contracts(huge);
  mapped_provider<span_provider, page_size_set{4096}> base(inner);
  passes_both_contracts(base);
  // A platform's provider, whose chunk is many pages.
  span_provider chunked(memory.span(), 4096, huge_page_2m);
  mapped_provider<span_provider, page_size_set{4096, huge_page_2m}> platform(chunked);
  CHECK_EQ(platform.chunk_size(), huge_page_2m);
  passes_both_contracts(platform);
#if !VTR_ALLOC_PAGES_FROM_NEW // else each run is one ::operator new block, returned whole
  // The system pages, as a no-OS image's heap would take them.
  pages_provider pages;
  mapped_provider<pages_provider, page_size_set{4096, huge_page_2m}> system(pages);
  passes_both_contracts(system);
#endif
}

TEST_CASE("allocators: a mapped provider grants the largest mapped size up to the request") {
  const huge_region memory;
  span_provider inner(memory.span());
  mapped_provider<span_provider, page_size_set{4096, huge_page_2m}> p(inner);
  auto run = p.allocate_huge(huge_page_2m, 4096, huge_page_2m);
  REQUIRE(run.has_value());
  CHECK_EQ(run->page_bytes, huge_page_2m);
  CHECK(!p.decommit(run->memory)); // the map is not changed
  CHECK(!may_take_pages<decltype(p)>);
  CHECK_EQ(p.used(), huge_page_2m);
  p.deallocate(run->memory, 4096);
  auto small = p.allocate_huge(2 * 65536, 4096, 65536); // a size the map does not have
  REQUIRE(small.has_value());
  CHECK_EQ(small->page_bytes, 4096u);
  p.deallocate(small->memory, 4096);
  // More than there is: exhaustion, at once, with nothing taken.
  auto too_much = p.allocate_huge(5 * huge_page_2m, 4096, huge_page_2m);
  REQUIRE(!too_much.has_value());
  CHECK(too_much.error() == alloc_error::out_of_memory);
  CHECK_EQ(p.used(), 0u);
}

TEST_CASE("allocators: a mapped provider panics on a misfit map or decommit") {
  alignas(4096) static std::byte mem[4 * 4096];
  CHECK(panics([] {
    span_provider inner(mem);
    mapped_provider<span_provider, page_size_set{8192}> p(inner); // its page is 4096
  }));
  CHECK(panics([] {
    span_provider inner(mem);
    mapped_provider<span_provider, page_size_set{4096}> p(inner);
    (void)p.decommit(std::span<std::byte>(mem).subspan(64, 4096));
  }));
  CHECK(panics([] {
    span_provider inner(mem);
    mapped_provider<span_provider, page_size_set{4096}> p(inner);
    (void)p.decommit(std::span<std::byte>(mem).first(100));
  }));
  CHECK(panics([] {
    span_provider inner(mem);
    mapped_provider<span_provider, page_size_set{4096}> p(inner);
    (void)p.decommit({});
  }));
  CHECK(!panics([] {
    span_provider inner(mem);
    mapped_provider<span_provider, page_size_set{4096}> p(inner);
    (void)p.decommit(std::span<std::byte>(mem).first(4096));
  }));
}

TEST_CASE("allocators: free list heap random workload coalesces fully") {
  alignas(64) static std::byte mem[256 * 1024];
  free_list_heap h(mem);
  const auto cap = h.stats().capacity;
  std::mt19937 rng(42);
  std::vector<std::pair<void*, std::size_t>> live;
  for (int i = 0; i < 20000; ++i) {
    if (live.empty() || rng() % 3) {
      std::size_t n = 1 + rng() % 2000;
      void* p = h.allocate(n, 16);
      if (p) {
        CHECK_EQ(reinterpret_cast<std::uintptr_t>(p) % 16, 0u);
        std::memset(p, i & 0xff, n);
        live.emplace_back(p, n);
      }
    } else {
      std::size_t k = rng() % live.size();
      h.deallocate(live[k].first);
      live[k] = live.back();
      live.pop_back();
    }
  }
  for (auto& [p, n] : live)
    h.deallocate(p);
  CHECK_EQ(h.stats().used, 0u);
  // Fully coalesced: one allocation of nearly the whole capacity succeeds.
  void* big = h.allocate(cap - 64, 16);
  CHECK(big != nullptr);
  h.deallocate(big);
}

TEST_CASE("allocators: heap rejects over-aligned requests") {
  alignas(64) static std::byte mem[4096];
  free_list_heap h(mem);
  CHECK(h.allocate(10, 64) == nullptr);
  CHECK_EQ(h.stats().failures, 1u);
}
