// block_page: blocks handed out once, taken back from the owner and from other heaps, in
// every build shape. That the unselected parts cost nothing is gheap_page_footprint's.
#include <vtr/gheap/page.hpp>
#include <vtr/gheap/segment.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <thread>
#include <type_traits>
#include <vector>

using namespace vtr;
using gheap::block_page;
using gheap::hardened;
using gheap::no_hardening;

namespace {

constexpr std::uint32_t block_bytes = 48;
constexpr std::uint32_t capacity = 5;

using shared_page = block_page<alloc::concurrent, no_hardening>;
enum class freed_by : std::uint8_t { owner, other };

struct block_area {
  alignas(16) std::byte bytes[capacity * block_bytes];
};

// Whether `block` is one of the area's, whole.
bool is_block_of(const block_area& area, const void* block) {
  const auto offset = static_cast<const std::byte*>(block) - area.bytes;
  return offset >= 0 && offset < std::ptrdiff_t{sizeof area.bytes} && offset % block_bytes == 0;
}

// Every block out, each a different one of the area's and written over whole.
template <class Page>
std::vector<void*> take_all(Page& page, block_area& area) {
  std::vector<void*> out;
  while (void* block = page.allocate(area.bytes)) {
    REQUIRE(out.size() < capacity);
    CHECK(is_block_of(area, block));
    CHECK(std::ranges::find(out, block) == out.end());
    std::memset(block, 0xee, block_bytes);
    out.push_back(block);
  }
  return out;
}

// Rounds of taking every block and freeing them all, by `who`.
template <class Page>
void serves_rounds(Page& page, freed_by who = freed_by::owner) {
  block_area area;
  for (int round = 0; round < 3; ++round) {
    const std::vector<void*> blocks = take_all(page, area);
    CHECK_EQ(blocks.size(), std::size_t{capacity});
    CHECK_EQ(page.used(), capacity);
    for (void* block : blocks)
      who == freed_by::owner ? page.deallocate(block) : page.deallocate_remote(block);
  }
  CHECK_EQ(take_all(page, area).size(), std::size_t{capacity});
}

} // namespace

TEST_CASE("gheap page: every block is served once a round, on one core") {
  block_page<alloc::local, no_hardening> plain(block_bytes, capacity, {});
  serves_rounds(plain);
  block_page<alloc::local, hardened> keyed(block_bytes, capacity, hardened::page_key(0x5a5a1234));
  serves_rounds(keyed);
}

TEST_CASE("gheap page: on one core whose a page is takes no memory and is not looked at") {
  using one = gheap::heap_id<alloc::local>;
  static int a, b;
  CHECK(std::is_empty_v<one>);
  CHECK(one::of(&a) == one::of(&b));
  using many = gheap::heap_id<alloc::concurrent>;
  CHECK(many::of(&a) != many::of(&b));
}

TEST_CASE(
    "gheap page: with more cores a run's descriptor is two cache lines, on one it is packed") {
  using many = gheap::page_slot<alloc::concurrent, hardened>;
  CHECK_EQ(alignof(many), shared_page::cache_line);
  CHECK_EQ(sizeof(many), 2 * shared_page::cache_line);
  using one = gheap::page_slot<alloc::local, hardened>;
  CHECK_EQ(alignof(one), alignof(void*));
  CHECK(sizeof(one) <= 6 * sizeof(void*) + 4 * sizeof(std::uint32_t));
}

TEST_CASE("gheap page: every block is served once a round, freed by its owner or another heap") {
  shared_page mine(block_bytes, capacity, {});
  serves_rounds(mine);
  shared_page theirs(block_bytes, capacity, {});
  serves_rounds(theirs, freed_by::other);
  block_page<alloc::concurrent, hardened> keyed(block_bytes, capacity,
                                                hardened::page_key(0x5a5a1234));
  serves_rounds(keyed, freed_by::other);
}

TEST_CASE("gheap page: another heap's free is counted when the owner takes it back") {
  block_area area;
  shared_page page(block_bytes, 2, {});
  void* const first = page.allocate(area.bytes);
  void* const second = page.allocate(area.bytes);
  REQUIRE(second != nullptr);
  page.deallocate(first);
  CHECK_EQ(page.used(), 1u);
  page.deallocate_remote(second);
  CHECK_EQ(page.used(), 1u); // the owner has not looked yet
  CHECK(page.allocate(area.bytes) == first);
  CHECK(page.allocate(area.bytes) == second);
  CHECK_EQ(page.used(), 2u);
  CHECK(page.allocate(area.bytes) == nullptr);
  CHECK_EQ(page.used(), 2u);
}

TEST_CASE("gheap page: a hardened page's links are not the pointers they lead to") {
  block_area area;
  constexpr std::uintptr_t key = 0x5a5a1234;
  block_page<alloc::local, hardened> page(block_bytes, capacity, hardened::page_key(key));
  void* const first = page.allocate(area.bytes);
  void* const second = page.allocate(area.bytes);
  page.deallocate(first);
  page.deallocate(second);
  std::uintptr_t link = 0;
  std::memcpy(&link, second, sizeof link);
  CHECK_EQ(link, reinterpret_cast<std::uintptr_t>(first) ^ key);
  std::memcpy(&link, first, sizeof link);
  CHECK_EQ(link, key); // the list's end too
  CHECK(!std::is_default_constructible_v<hardened::page_key>);
}

TEST_CASE("gheap page: blocks too small or misaligned for a link are refused") {
  using page = block_page<alloc::local, no_hardening>;
  CHECK(testing::panics([] { page(sizeof(gheap::free_link) / 2, 1, {}); }));
  CHECK(testing::panics([] { page(sizeof(gheap::free_link) + 1, 1, {}); }));
  CHECK(!testing::panics([] { page(sizeof(gheap::free_link), 1, {}); }));
}

// The owner allocates and passes each block to one of three threads, which check the stamp
// the owner left, overwrite the block and free it. A block handed out while still in use, or
// a link read before the freeing thread's writes, shows as a bad stamp (or to TSan).
TEST_CASE("gheap page: three threads free to a page while its owner allocates") {
  constexpr std::size_t threads = 3;
  constexpr std::uint32_t blocks_each = 64, total = 30000;
  struct stamped {
    std::uint64_t sequence, copy;
  };
  std::vector<stamped> area(blocks_each);
  auto* const blocks = reinterpret_cast<std::byte*>(area.data());
  block_page<alloc::concurrent, hardened> page(sizeof(stamped), blocks_each,
                                               hardened::page_key(0x9e3779b9));
  std::array<std::atomic<stamped*>, threads> slots{};
  std::atomic<bool> done{false};
  std::atomic<std::uint32_t> bad{0}, freed{0};
  std::vector<std::thread> freeing;
  for (std::uint32_t t = 0; t < threads; ++t)
    freeing.emplace_back([&, t] {
      for (;;) {
        const bool last = done.load(std::memory_order_acquire);
        stamped* const block = slots[t].exchange(nullptr, std::memory_order_acquire);
        if (block == nullptr) {
          if (last)
            return;
          std::this_thread::yield();
          continue;
        }
        if (block->copy != ~block->sequence)
          bad.fetch_add(1);
        std::memset(static_cast<void*>(block), 0xee, sizeof *block);
        page.deallocate_remote(block);
        freed.fetch_add(1);
      }
    });
  std::uint32_t own = 0;
  for (std::uint64_t i = 0; i < total;) {
    void* const memory = page.allocate(blocks);
    if (memory == nullptr) { // every block out: wait for a thread to free one
      std::this_thread::yield();
      continue;
    }
    auto* const block = ::new (memory) stamped{i, ~i};
    const std::size_t to = i++ % (threads + 1);
    if (to == threads) { // one block in four is the owner's own free
      page.deallocate(block);
      ++own;
      continue;
    }
    while (slots[to].load(std::memory_order_relaxed) != nullptr)
      std::this_thread::yield();
    slots[to].store(block, std::memory_order_release);
  }
  done.store(true, std::memory_order_release);
  for (std::thread& thread : freeing)
    thread.join();
  CHECK_EQ(bad.load(), 0u);
  CHECK_EQ(own, total / 4);
  CHECK_EQ(freed.load(), total - total / 4); // far more than the page's blocks: served again
  std::uint32_t out = 0;
  while (out <= blocks_each && page.allocate(blocks) != nullptr)
    ++out;
  CHECK_EQ(out, blocks_each); // none lost
  CHECK_EQ(page.used(), blocks_each);
}
