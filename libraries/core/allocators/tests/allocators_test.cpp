#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/testing/provider_contract.hpp>
#include <vtr/testing/testing.hpp>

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
  alignas(16384) static std::byte mem[8 * 4096];
  span_provider p(mem);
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
  alignas(8192) static std::byte mem[4 * 4096];
  span_provider p(std::span<std::byte>(mem + 100, 3 * 4096), 4096, 4096);
  CHECK_EQ(p.capacity(), 2u * 4096);
  auto a = p.allocate(4096, 4096);
  REQUIRE(a.has_value());
  CHECK(a->data() == mem + 4096);
  span_provider chunked(mem, 4096, 8192);
  CHECK_EQ(chunked.chunk_size(), 8192u);
  CHECK_EQ(chunked.capacity(), sizeof mem);
  auto b = chunked.allocate(4096, 4096);
  REQUIRE(b.has_value());
  CHECK_EQ(chunked.used(), 8192u);
  // Its whole chunk goes back: at the bump, so the bump drops to the span's start.
  chunked.deallocate(*b, 4096);
  CHECK(chunked.allocate(sizeof mem, 4096).has_value());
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
  alignas(8192) static std::byte mem[4 * 8192];
  region_provider<1> p(4096, 8192);
  CHECK(p.add(mem));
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

TEST_CASE("allocators: span arena mark and rewind") {
  alignas(64) static std::byte mem[1024];
  span_arena a(mem);
  void* x = a.allocate(100, 8);
  auto m = a.mark();
  void* y = a.allocate(200, 64);
  CHECK(x && y);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(y) % 64, 0u);
  a.rewind(m);
  CHECK(a.allocate(200, 64) == y);
  CHECK(a.allocate(2000) == nullptr);
  a.reset();
  CHECK_EQ(a.used(), 0u);
}

static_assert(arena_allocator<span_arena> && arena_allocator<arena_ref>);

TEST_CASE("allocators: arena_ref allocates from the arena it refers to") {
  alignas(16) static std::byte mem[64];
  span_arena a(mem);
  arena_ref r = a;
  CHECK(r.refers_to(&a));
  void* p = r.allocate(40, 8);
  CHECK(p == mem);
  CHECK_EQ(a.used(), 40u);
  CHECK(r.allocate(40, 8) == nullptr); // full
  arena_ref none;
  CHECK(!none.refers_to(&a));
  CHECK(none.allocate(1, 1) == nullptr); // no arena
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
