#include <vtr/allocators/first_of.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/limited.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/allocators/testing/counting.hpp>
#include <vtr/allocators/testing/provider_contract.hpp>
#include <vtr/testing/testing.hpp>

#include <atomic>
#include <new>
#include <random>
#include <thread>
#include <vector>
#include <vtr/testing/panics.hpp>

using namespace vtr::alloc;
using vtr::testing::panics;
using vtr::testing::panics_saying;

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
  struct taken {
    std::byte* p;
    std::size_t n;
    std::byte fill;
  };
  std::vector<taken> live;
  std::size_t spoiled = 0;
  const auto give_back = [&](const taken& t) {
    for (std::size_t i = 0; i < t.n; ++i)
      spoiled += t.p[i] != t.fill;
    h.deallocate(t.p);
  };
  for (int i = 0; i < 20000; ++i) {
    if (live.empty() || rng() % 3) {
      const std::size_t n = 1 + rng() % 2000;
      const std::size_t align = std::size_t{16} << rng() % 6;
      if (auto* p = static_cast<std::byte*>(h.try_allocate(n, align))) {
        CHECK_EQ(reinterpret_cast<std::uintptr_t>(p) % align, 0u);
        const taken t{p, n, static_cast<std::byte>(i)};
        std::memset(p, i & 0xff, n);
        live.push_back(t);
      }
    } else {
      const std::size_t k = rng() % live.size();
      give_back(live[k]);
      live[k] = live.back();
      live.pop_back();
    }
  }
  for (const taken& t : live)
    give_back(t);
  CHECK_EQ(spoiled, 0u); // no two blocks shared a byte
  CHECK_EQ(h.stats().used, 0u);
  // Fully coalesced: one allocation of nearly the whole capacity succeeds.
  void* big = h.allocate(cap - 64, 16);
  CHECK(big != nullptr);
  h.deallocate(big);
}

TEST_CASE("allocators: free list heap aligns to what is asked, and keeps what lies before") {
  alignas(1024) static std::byte mem[8192];
  free_list_heap h(mem);
  const auto at = [](const void* p) { return reinterpret_cast<std::uintptr_t>(p); };
  for (const std::size_t align : {1u, 2u, 16u, 32u, 64u, 128u, 1024u}) {
    void* p = h.allocate(10, align);
    REQUIRE(p != nullptr);
    CHECK_EQ(at(p) % align, 0u);
    CHECK_EQ(at(p) % 16, 0u);
    h.deallocate(p, 10, align);
    CHECK_EQ(h.stats().used, 0u);
  }
  CHECK_EQ(at(h.allocate(40)) % 64, 0u); // natural: a block of 40 bytes on a cache line
  void* high = h.allocate(10, 1024);
  void* low = h.allocate(10, 16); // from the gap
  CHECK(low < high);
}

TEST_CASE("allocators: try_allocate of a free list heap answers what it cannot hold or align") {
  alignas(64) static std::byte mem[4096];
  free_list_heap h(mem);
  const std::size_t whole = h.stats().capacity - 32;
  CHECK(h.try_allocate(whole + 1, 16) == nullptr);
  CHECK(h.try_allocate(whole, 64) == nullptr); // it would fit, but not on the boundary
  CHECK(h.try_allocate(SIZE_MAX, 16) == nullptr);
  CHECK(h.try_allocate(SIZE_MAX - 32, 16) == nullptr);
  CHECK(h.try_allocate(1, SIZE_MAX / 2 + 1) == nullptr);
  CHECK_EQ(h.stats().failures, 5u);
  CHECK_EQ(h.stats().used, 0u);
  CHECK(h.allocate(whole, 16) != nullptr);
}

TEST_CASE("allocators: a free list heap without room ends the program") {
  alignas(16) static std::byte mem[4096];
  free_list_heap h(mem);
  CHECK(
      panics_saying("out of memory: free-list heap, 5000 bytes", [&] { (void)h.allocate(5000); }));
  CHECK(panics_saying("valid_alignment", [&] { (void)h.try_allocate(1, 48); }));
}

TEST_CASE("allocators: a free list heap knows the addresses of its region") {
  alignas(16) static std::byte mem[256];
  const std::span<std::byte> middle = std::span<std::byte>(mem).subspan(16, 128);
  free_list_heap h(middle);
  CHECK(!h.owns(mem + 15));
  CHECK(h.owns(mem + 16));
  CHECK(h.owns(mem + 143));
  CHECK(!h.owns(mem + 144));
  CHECK(!h.owns(nullptr));
}

namespace {
alignas(64) std::byte near_memory[1024];
free_list_heap near_heap(near_memory);
using near_first = first_of<global<near_heap>, default_pool>;
} // namespace

TEST_CASE("allocators: first_of takes from the first, then the second, and gives each its own") {
  near_first both;
  void* a = both.allocate(600, 16);
  void* b = both.allocate(600, 16);
  REQUIRE(a != nullptr && b != nullptr);
  CHECK(near_heap.owns(a));
  CHECK(!near_heap.owns(b));
  both.deallocate(b, 600, 16);
  CHECK(near_heap.stats().used != 0);
  both.deallocate(a, 600, 16);
  CHECK_EQ(near_heap.stats().used, 0u);
  void* again = both.allocate(600, 16);
  CHECK_EQ(again, a);
  both.deallocate(again, 600, 16);
  // What the second has no memory for either ends the program, in the second.
  CHECK(panics_saying("out of memory: page heap, ", [&] { (void)both.allocate(SIZE_MAX, 16); }));

  CHECK_EQ(sizeof(std::vector<int, std_allocator<int, near_first>>), sizeof(std::vector<int>));
  CHECK_EQ(sizeof(std::vector<int, std_allocator<int>>), sizeof(std::vector<int>));
  testing::counting<> memory;
  CHECK(!knows_its_own<allocator_ref<testing::counting<>>>);
  first_of<global<near_heap>, allocator_ref<testing::counting<>>> counted{{}, memory};
  void* large = counted.allocate(5000, 16);
  CHECK_EQ(memory.out(), 1u);
  counted.deallocate(large, 5000, 16);
  CHECK_EQ(memory.out(), 0u);
}

TEST_CASE("allocators: first_of over a heap by reference, and over another first_of") {
  alignas(64) std::byte far_memory[1024];
  free_list_heap far_heap(far_memory);
  using far = allocator_ref<free_list_heap>;
  using two_heaps = first_of<global<near_heap>, far>;
  CHECK(!knows_its_own<first_of<far, default_pool>>); // the pool cannot say
  first_of<two_heaps, default_pool> three{two_heaps{{}, far_heap}, {}};
  void* blocks[3];
  for (void*& block : blocks) {
    block = three.allocate(600, 16);
    REQUIRE(block != nullptr);
  }
  CHECK(near_heap.owns(blocks[0]));
  CHECK(far_heap.owns(blocks[1]));
  CHECK(!near_heap.owns(blocks[2]) && !far_heap.owns(blocks[2]));
  for (void* block : blocks)
    three.deallocate(block, 600, 16);
  CHECK_EQ(near_heap.stats().used, 0u);
  CHECK_EQ(far_heap.stats().used, 0u);
}

namespace {
constinit limited<> all_visitors(1000);
} // namespace

TEST_CASE("allocators: a limited allocator refuses past its limit and counts what comes back") {
  limited<global<all_visitors>> hers(600);
  void* a = hers.allocate(400);
  REQUIRE(a != nullptr);
  CHECK_EQ(hers.left(), 200u);
  CHECK_EQ(all_visitors.left(), 600u);
  CHECK(hers.allocate(201) == nullptr); // her own limit
  CHECK(hers.allocate(SIZE_MAX) == nullptr);
  CHECK_EQ(hers.left(), 200u);
  limited<global<all_visitors>> his(1000);
  CHECK(his.allocate(601) == nullptr); // the limit of all, which costs him nothing
  CHECK_EQ(his.left(), 1000u);
  void* b = his.allocate(600); // the last byte
  REQUIRE(b != nullptr);
  CHECK_EQ(all_visitors.left(), 0u);
  his.deallocate(nullptr, 5);
  his.deallocate(b, 600);
  hers.deallocate(a, 400);
  CHECK_EQ(his.left(), 1000u);
  CHECK_EQ(hers.left(), 600u);
  CHECK_EQ(all_visitors.left(), 1000u);
}

TEST_CASE("allocators: only an allocator with a limit says that it can refuse") {
  CHECK(!can_refuse<default_pool>);
  CHECK(!can_refuse<pages>);
  CHECK(!can_refuse<free_list_heap>);
  CHECK(!can_refuse<near_first>);
  CHECK(can_refuse<limited<>> && can_refuse<limited<>&>);
  CHECK(can_refuse<global<all_visitors>>);
  CHECK(can_refuse<allocator_ref<limited<>>>);
  CHECK(can_refuse<first_of<global<near_heap>, limited<>>>);
  CHECK(can_refuse<single_instance_pool<limited<>>>);
}

TEST_CASE("allocators: threads that ask a limited allocator at once never pass its limit") {
  limited<default_pool, concurrent> few(100);
  std::atomic<int> out{0}, most{0}, served{0};
  {
    std::vector<std::jthread> threads;
    for (int t = 0; t < 4; ++t)
      threads.emplace_back([&] {
        for (int i = 0; i < 20'000; ++i)
          if (void* block = few.allocate(60)) { // room for one at a time
            const int now = ++out;
            if (now > most)
              most = now;
            ++served;
            --out;
            few.deallocate(block, 60);
          }
      });
  }
  CHECK(served > 0);
  CHECK_EQ(most.load(), 1);
  CHECK_EQ(few.left(), 100u);
}

TEST_CASE("allocators: the counting allocator counts, and finds a second free") {
  testing::counting<> memory;
  void* a = memory.allocate(100);
  void* b = memory.allocate(28);
  CHECK_EQ(memory.out(), 2u);
  CHECK_EQ(memory.bytes_out(), 128u);
  memory.deallocate(a, 100);
  CHECK_EQ(memory.out(), 1u);
  CHECK_EQ(memory.bytes_out(), 28u);
  a = memory.allocate(7);
  CHECK(a != nullptr);
  CHECK_EQ(memory.taken(), 3u);
  memory.deallocate(a, 7);
  memory.deallocate(b, 28);
  memory.deallocate(nullptr, 0);
  CHECK_EQ(memory.out(), 0u);
  CHECK_EQ(memory.bytes_out(), 0u);
  int not_taken = 0;
  CHECK(panics([&] { memory.deallocate(&not_taken, 0); }));
  void* c = memory.allocate(8);
  CHECK(panics([&] { memory.deallocate(c, 9); }));
  memory.deallocate(c, 8);
  limited<> ten(10);
  testing::counting<allocator_ref<limited<>>> small{ten};
  CHECK(small.allocate(11) == nullptr); // a limit under it: nothing to count
  CHECK_EQ(small.out(), 0u);
  CHECK_EQ(small.taken(), 0u);
}

TEST_CASE("allocators: a container at its limit gets out_of_space and stays as it was") {
  limited<> memory(40);
  using few = std_allocator<int, allocator_ref<limited<>>>;
  std::vector<int, few> numbers({1, 2, 3}, few(memory));
  bool refused = false;
  try {
    numbers.reserve(100);
  } catch (const vtr::out_of_space& e) {
    refused = e.is(vtr::errc::no_space);
  }
  CHECK(refused);
  CHECK_EQ(numbers.size(), 3u);
  CHECK_EQ(numbers[2], 3);

  refused = false;
  memory_resource_adapter<allocator_ref<limited<>>> resource(memory);
  try {
    (void)resource.allocate(100);
  } catch (const vtr::out_of_space& e) {
    refused = e.is(vtr::errc::no_space);
  }
  CHECK(refused);
}

TEST_CASE("allocators: a container that asks for more than there is ends the program") {
  CHECK(panics_saying("out of memory: std_allocator, ",
                      [] { (void)std_allocator<int>().allocate(SIZE_MAX / 2); }));
}
