#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/testing/provider_contract.hpp>
#include <vtr/testing/testing.hpp>

#include <random>
#include <vector>

using namespace vtr::alloc;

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
