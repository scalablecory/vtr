// What the hardened policy catches: each check by its own message, so that none passes by
// another's panic, and that correct use, and blocks that look like anything, do not trip them.
#include "heap_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <unistd.h>
#include <vector>
#include <vtr/random/siphash.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace gheap_test;

namespace {

using one_core = one_heap<gheap::heap_policy<alloc::local, gheap::hardened>>;
using shared_policy = gheap::heap_policy<alloc::concurrent, gheap::hardened>;
using many_cores = one_heap<shared_policy>;

// The message `call` panics with, or "" when it returns.
template <class F>
std::string panic_of(F call) {
  int ends[2];
  REQUIRE(pipe(ends) == 0);
  const bool died = testing::panics([&] {
    dup2(ends[1], STDERR_FILENO);
    call();
  });
  close(ends[1]);
  std::string said;
  char part[256];
  for (ssize_t got; (got = read(ends[0], part, sizeof part)) > 0;)
    said.append(part, static_cast<std::size_t>(got));
  close(ends[0]);
  if (!died)
    return "";
  const std::string prefix = "vtr panic: ";
  const std::size_t start = said.find(prefix), end = said.find(" (", start);
  REQUIRE(start != std::string::npos);
  return said.substr(start + prefix.size(), end - start - prefix.size());
}

const std::string twice = "gheap: double free";
const std::string foreign = "gheap: not a block of this heap";
const std::string foreign_or_twice = "gheap: not a block of this heap, or freed twice";
const std::string written = "gheap: a freed block was written to";

} // namespace

TEST_CASE("gheap hardening: every page has a key of its own, drawn from the seed and the heap") {
  std::vector<std::uintptr_t> keys;
  for (const gheap::hardened::seed& seed :
       {random::key{1, 7}, random::key{2, 7}, random::key{1, 8}}) {
    gheap::hardened::key_sources heaps;
    for (int heap = 0; heap < 2; ++heap) {
      gheap::hardened::key_source from = heaps.next();
      for (int page = 0; page < 1000; ++page)
        keys.push_back(from.next(seed).bits);
    }
  }
  std::sort(keys.begin(), keys.end());
  CHECK(std::adjacent_find(keys.begin(), keys.end()) == keys.end());
}

// Whoever knows a page's key must not get another's from it: only a keyed function of what
// the page is gives that, so the keys are held to one.
TEST_CASE("gheap hardening: a page's key is SipHash-2-4 of its heap's number and its own") {
  const gheap::hardened::seed seed{0x0706050403020100u, 0x0f0e0d0c0b0a0908u};
  gheap::hardened::key_sources heaps;
  for (std::uint64_t heap = 0; heap < 3; ++heap) {
    gheap::hardened::key_source from = heaps.next();
    for (std::uint64_t page = 0; page < 3; ++page) {
      const std::uint64_t which[] = {heap, page};
      CHECK_EQ(from.next(seed).bits,
               static_cast<std::uintptr_t>(random::siphash24_words(seed, which)));
    }
  }
}

// A thread's heap is often where the last thread's was.
TEST_CASE("gheap hardening: a heap made where another was does not draw its keys again") {
  recording_provider provider;
  gheap::segment_store<recording_provider, shared_policy> store(provider,
                                                                test_seed<shared_policy>());
  const auto first_key = [&store](std::optional<gheap::heap<decltype(store)>>& at) {
    at.emplace(store);
    void* const only = at->allocate(64);
    std::uintptr_t key = 0;
    at->deallocate(only);
    std::memcpy(&key, only, sizeof key); // a link to nowhere is the page's key
    at.reset();
    return key;
  };
  std::optional<gheap::heap<decltype(store)>> at;
  std::vector<std::uintptr_t> keys;
  for (int heap = 0; heap < 4; ++heap)
    keys.push_back(first_key(at));
  std::sort(keys.begin(), keys.end());
  CHECK(keys.front() != 0);
  CHECK(std::adjacent_find(keys.begin(), keys.end()) == keys.end());
}

TEST_CASE("gheap hardening: a second free of a small block panics, whoever frees it when") {
  many_cores one;
  gheap::heap other(one.store);
  auto& mine = one.heap;
  void* const keep = mine.allocate(64);
  void* const block = mine.allocate(64);
  CHECK_EQ(panic_of([&] {
             mine.deallocate(block);
             mine.deallocate(block);
           }),
           twice);
  CHECK_EQ(panic_of([&] { // with another free between, so the lists hold two blocks
             mine.deallocate(keep);
             mine.deallocate(block);
             mine.deallocate(block, 64, 0);
           }),
           twice);
  CHECK_EQ(panic_of([&] { // in the other heap's chain
             other.deallocate(block);
             mine.deallocate(block);
           }),
           twice);
  CHECK_EQ(panic_of([&] { // on the page's remote list
             other.deallocate(block);
             other.collect();
             other.deallocate(block);
           }),
           twice);
  CHECK_EQ(panic_of([&] {
             mine.deallocate(block);
             other.deallocate(block);
           }),
           twice);
  mine.deallocate(block);
  mine.deallocate(keep);
}

TEST_CASE("gheap hardening: a block that is free panics when it is reallocated, in place or not") {
  many_cores one;
  gheap::heap other(one.store);
  auto& mine = one.heap;
  void* const block = mine.allocate(64);
  CHECK(mine.reallocate(block, 60) == block); // one that is out: whose heap's it is, no matter
  CHECK(other.reallocate(block, 64) == block);
  // In place, freed and reallocated by either heap.
  const auto in_place = [&](auto& freeing, auto& asking) {
    return panic_of([&] {
      freeing.deallocate(block);
      (void)asking.reallocate(block, 60);
    });
  };
  CHECK_EQ(in_place(mine, mine), twice);
  CHECK_EQ(in_place(mine, other), twice);
  CHECK_EQ(in_place(other, mine), twice);
  CHECK_EQ(in_place(other, other), twice);
  // To another size, where there is no memory for the new block: asking for one first would end
  // the program with another message.
  const auto moving = [&](auto& freeing, auto& asking) {
    return panic_of([&] {
      freeing.deallocate(block);
      one.provider.fail_after = 0;
      (void)asking.reallocate(block, 3 << 20);
    });
  };
  CHECK_EQ(moving(mine, mine), twice);
  CHECK_EQ(moving(mine, other), twice);
  CHECK_EQ(moving(other, mine), twice);
  CHECK_EQ(moving(other, other), twice);
  // The next block of the page, which nobody was given yet.
  CHECK_EQ(panic_of([&] { (void)mine.reallocate(static_cast<std::byte*>(block) + 64, 60); }),
           "gheap: a block never handed out");
  mine.deallocate(block);
}

// The size is asked while others write to the block, so its bytes are not looked at.
TEST_CASE("gheap hardening: the size of a block is told by its address alone, free or not") {
  many_cores one;
  void* const keep = one.heap.allocate(64);
  void* const block = one.heap.allocate(64);
  one.heap.deallocate(block);
  CHECK_EQ(one.heap.usable_size(block), 64u);
  CHECK_EQ(many_cores::heap_type::usable_size(one.store, block), 64u);
  one.heap.deallocate(keep);
}

// Each way to give up a block, with each thing wrong with it: a way that lacks a check shows.
TEST_CASE("gheap hardening: every way to give up a block makes the same checks") {
  many_cores one;
  gheap::heap other(one.store);
  auto& mine = one.heap;
  using heap_type = many_cores::heap_type;
  const auto block = static_cast<std::byte*>(mine.allocate(64));
  static int elsewhere;
  const auto each = [&](const std::string& expected, std::size_t bytes, auto bad, bool own_only) {
    const auto check = [&](const char* way, auto give_up) {
      const std::string said = panic_of([&] { give_up(bad()); });
      if (said != expected)
        std::fprintf(stderr, "%s\n", way);
      CHECK_EQ(said, expected);
    };
    check("free", [&](void* p) { mine.deallocate(p); });
    check("sized free", [&](void* p) { mine.deallocate(p, bytes, 0); });
    check("reallocate", [&](void* p) { (void)mine.reallocate(p, 60); });
    if (own_only)
      return;
    check("another heap's free", [&](void* p) { other.deallocate(p); });
    check("another heap's sized free", [&](void* p) { other.deallocate(p, bytes, 0); });
    check("another heap's reallocate", [&](void* p) { (void)other.reallocate(p, 60); });
    check("no heap's free", [&](void* p) { heap_type::deallocate_unowned(one.store, p); });
    check("no heap's sized free",
          [&](void* p) { heap_type::deallocate_unowned(one.store, p, bytes, 0); });
  };
  each(foreign, 64, [&]() -> void* { return &elsewhere; }, false);
  each("gheap: not the start of a block", 64, [&]() -> void* { return block + 16; }, false);
  each(
      twice, 64,
      [&]() -> void* {
        mine.deallocate(block);
        return block;
      },
      false);
  each("gheap: a block never handed out", 64, [&]() -> void* { return block + 64; }, true);
  const std::string size = "gheap: freed with another size than allocated";
  CHECK_EQ(panic_of([&] { mine.deallocate(block, 200, 0); }), size);
  CHECK_EQ(panic_of([&] { other.deallocate(block, 200, 0); }), size);
  CHECK_EQ(panic_of([&] { heap_type::deallocate_unowned(one.store, block, 200, 0); }), size);
  mine.deallocate(block);
}

TEST_CASE("gheap hardening: a block whose segment the map has to search for is freed, and once") {
  one_core one;
  constexpr std::size_t bytes = 4000;
  std::vector<void*> out;
  const auto found_at_once = [&] {
    const auto at = reinterpret_cast<std::uintptr_t>(out.back());
    return one.store.owns_segment_at_once(
        reinterpret_cast<const void*>(at - at % one_core::store_type::segment_bytes));
  };
  do {
    out.push_back(one.heap.allocate(bytes));
    REQUIRE(out.back() != nullptr);
    REQUIRE(out.size() < 100'000u);
  } while (found_at_once());
  void* const block = out.back();
  out.push_back(one.heap.allocate(bytes)); // so that the page stays
  REQUIRE(!found_at_once());
  CHECK_EQ(panic_of([&] { one.heap.deallocate(block, 200, 0); }),
           "gheap: freed with another size than allocated");
  const auto free_twice = [&] {
    one.heap.deallocate(block);
    one.heap.deallocate(block);
  };
  CHECK_EQ(panic_of(free_twice), twice);
  CHECK_EQ(panic_of([&] { one.heap.deallocate(static_cast<std::byte*>(block) + 16); }),
           "gheap: not the start of a block");
  for (std::size_t i = 0; i < out.size(); ++i)
    i % 2 == 0 ? one.heap.deallocate(out[i]) : one.heap.deallocate(out[i], bytes, 0);
  CHECK(one.heap.inconsistency() == nullptr);
}

// A run's bytes are seldom a whole number of blocks, and in what is left over a block of the
// class would seem to start.
TEST_CASE("gheap hardening: a pointer past a page's last block panics, whoever gives it") {
  many_cores one;
  gheap::heap other(one.store);
  using classes = many_cores::store_type::classes;
  using heap_type = many_cores::heap_type;
  constexpr std::size_t bytes = 96, cls = classes::class_of(bytes, 16);
  static_assert(classes::starts_block(cls, classes::run_capacity(cls) * bytes));
  static_assert((classes::run_capacity(cls) + 1) * bytes > shared_policy::shape.page_bytes);
  auto* const block = static_cast<std::byte*>(one.heap.allocate(bytes, 16));
  void* const past = block + classes::run_capacity(cls) * bytes;
  const std::string inside = "gheap: not the start of a block";
  CHECK_EQ(panic_of([&] { one.heap.deallocate(past); }), "gheap: a block never handed out");
  CHECK_EQ(panic_of([&] { other.deallocate(past); }), inside);
  CHECK_EQ(panic_of([&] { other.deallocate(past, bytes, 16); }), inside);
  CHECK_EQ(panic_of([&] { (void)other.reallocate(past, bytes, 16); }), inside);
  CHECK_EQ(panic_of([&] { heap_type::deallocate_unowned(one.store, past); }), inside);
  CHECK_EQ(panic_of([&] { heap_type::deallocate_unowned(one.store, past, bytes, 16); }), inside);
  CHECK_EQ(panic_of([&] { (void)one.heap.usable_size(past); }), inside);
  one.heap.deallocate(block);
}

// Two threads that free one block at once may both find it live. Then it is on the remote list
// twice, which the owner meets as a loop.
TEST_CASE("gheap hardening: a block twice on a page's remote list panics when it is taken back") {
  using page = gheap::block_page<alloc::concurrent, gheap::hardened>;
  alignas(16) static std::byte area[4 * 32];
  const auto run = [](std::uint32_t out, std::uint32_t freed_twice) {
    page one(32, 4, gheap::hardened::page_key(77));
    void* blocks[4];
    for (std::uint32_t i = 0; i < out; ++i)
      blocks[i] = one.allocate(area);
    for (std::uint32_t i = 0; i < out - freed_twice; ++i)
      one.deallocate_remote(blocks[i]);
    one.deallocate_remote(blocks[0]);
    one.take_remote();
  };
  CHECK_EQ(panic_of([&] { run(3, 0); }), twice);
  CHECK_EQ(panic_of([&] { run(1, 0); }), twice);
}

TEST_CASE("gheap hardening: a pointer the heap never gave out panics") {
  one_core one;
  static int elsewhere;
  void* const block = one.heap.allocate(100);
  auto* const bytes = static_cast<std::byte*>(block);
  std::byte* const base = reinterpret_cast<std::byte*>(reinterpret_cast<std::uintptr_t>(block) &
                                                       ~std::uintptr_t{0x1fffff});
  CHECK_EQ(panic_of([&] { one.heap.deallocate(&elsewhere); }), foreign);
  CHECK_EQ(panic_of([&] { one.heap.deallocate(reinterpret_cast<void*>(8)); }), foreign);
  int on_stack = 0;
  CHECK_EQ(panic_of([&] { one.heap.deallocate(&on_stack); }), foreign);
  CHECK_EQ(panic_of([&] { (void)one.heap.usable_size(&elsewhere); }), foreign);
  CHECK_EQ(panic_of([&] { (void)one.heap.reallocate(&elsewhere, 5); }), foreign);
  CHECK_EQ(panic_of([&] { one.heap.deallocate(bytes + 16); }), "gheap: not the start of a block");
  CHECK_EQ(panic_of([&] { one.heap.deallocate(bytes + 128); }), "gheap: a block never handed out");
  CHECK_EQ(panic_of([&] { one.heap.deallocate(base + 64); }), foreign_or_twice);       // the header
  CHECK_EQ(panic_of([&] { one.heap.deallocate(base + 0x100000); }), foreign_or_twice); // no run
  CHECK_EQ(panic_of([&] { one.heap.deallocate(base); }), foreign_or_twice);
  one_core another;
  void* const theirs = another.heap.allocate(100);
  CHECK_EQ(panic_of([&] { one.heap.deallocate(theirs); }), foreign); // another store's
  another.heap.deallocate(theirs);
  one.heap.deallocate(block);
}

TEST_CASE("gheap hardening: a large block's second free, or a free inside one, panics") {
  one_core one;
  void* const large = one.heap.allocate(5 << 20);
  auto* const bytes = static_cast<std::byte*>(large);
  CHECK_EQ(panic_of([&] {
             one.heap.deallocate(large);
             one.heap.deallocate(large);
           }),
           foreign_or_twice);
  CHECK_EQ(panic_of([&] { one.heap.deallocate(bytes + 64); }), foreign);
  CHECK_EQ(panic_of([&] { one.heap.deallocate(bytes + (2 << 20)); }), foreign_or_twice);
  CHECK_EQ(panic_of([&] { (void)one.heap.usable_size(bytes + (2 << 20)); }), foreign_or_twice);
  one.heap.deallocate(large);
}

TEST_CASE("gheap hardening: a free whose page or segment has gone back since panics") {
  one_core one;
  void* const keep = one.heap.allocate(5000);
  void* const block = one.heap.allocate(100);
  CHECK_EQ(panic_of([&] {
             one.heap.deallocate(block);
             one.heap.collect_all();
             one.heap.deallocate(block);
           }),
           foreign_or_twice);
  CHECK_EQ(panic_of([&] {
             one.heap.deallocate(block);
             one.heap.deallocate(keep);
             one.heap.collect_all();
             one.heap.deallocate(block);
           }),
           foreign);
  one.heap.deallocate(block);
  one.heap.deallocate(keep);
}

TEST_CASE("gheap hardening: a free with the size of another class panics") {
  one_core one;
  void* const block = one.heap.allocate(100);
  void* const large = one.heap.allocate(3 << 20);
  const std::string size = "gheap: freed with another size than allocated";
  CHECK_EQ(panic_of([&] { one.heap.deallocate(block, 200, 0); }), size);
  CHECK_EQ(panic_of([&] { one.heap.deallocate(block, 16, 0); }), size);
  CHECK_EQ(panic_of([&] { one.heap.deallocate(large, 100, 0); }), size);
  CHECK_EQ(panic_of([&] { one.heap.deallocate(block, 3 << 20, 0); }), foreign_or_twice);
  one.heap.deallocate(block, 99, 0); // another size of its class is not told apart
  one.heap.deallocate(large, 4 << 20, 0);
}

TEST_CASE("gheap hardening: a freed block written to panics when it is handed out again") {
  one_core one;
  std::vector<std::byte*> blocks;
  for (int i = 0; i < 3; ++i)
    blocks.push_back(static_cast<std::byte*>(one.heap.allocate(32)));
  const auto after = [&](std::size_t offset, std::size_t bytes) {
    return panic_of([&] {
      one.heap.deallocate(blocks[1]);
      std::memset(blocks[1] + offset, 0x41, bytes);
      for (int i = 0; i < 3000; ++i) // more than the page holds
        (void)one.heap.allocate(32);
    });
  };
  CHECK_EQ(after(0, 1), written);                 // the link
  CHECK_EQ(after(sizeof(void*), 1), written);     // the mark
  CHECK_EQ(after(0, 2 * sizeof(void*)), written); // both
  CHECK_EQ(after(2 * sizeof(void*), 1), "");      // past them: not seen
  CHECK_EQ(panic_of([&] {                         // an overflow out of the block before it
             one.heap.deallocate(blocks[1]);
             std::memset(blocks[0], 0x41, 33);
             for (int i = 0; i < 3000; ++i)
               (void)one.heap.allocate(32);
           }),
           written);
  for (std::byte* block : blocks)
    one.heap.deallocate(block);
}

TEST_CASE("gheap hardening: a remote free written to since panics when the owner takes it back") {
  many_cores one;
  gheap::heap other(one.store);
  auto* const block = static_cast<std::byte*>(one.heap.allocate(64));
  CHECK_EQ(panic_of([&] {
             other.deallocate(block);
             other.collect();
             std::memset(block, 0x41, 4);
             one.heap.collect();
           }),
           written);
  one.heap.deallocate(block);
}

TEST_CASE("gheap hardening: a heap or a store destroyed with a block out panics") {
  CHECK_EQ(panic_of([] {
             one_core one;
             (void)one.heap.allocate(100);
           }),
           "gheap: a heap destroyed with blocks out");
  CHECK(panic_of([] {
          one_core one;
          (void)one.heap.allocate(3 << 20);
        }).starts_with("assertion failed: stats_.segments == 0"));
}

TEST_CASE("gheap hardening: blocks that hold any bytes, a freed block's own too, free as usual") {
  many_cores one;
  std::uintptr_t words[2];
  auto* const first = static_cast<std::byte*>(one.heap.allocate(64));
  auto* const second = static_cast<std::byte*>(one.heap.allocate(64));
  one.heap.deallocate(first);
  std::memcpy(words, first, sizeof words); // what it holds while free: its link and mark
  std::memcpy(second, words, sizeof words);
  one.heap.deallocate(second); // another address: the mark does not fit there
  for (int pattern = 0; pattern < 256; ++pattern) {
    void* const block = one.heap.allocate(64);
    std::memset(block, pattern, 64);
    one.heap.deallocate(block);
  }
  CHECK_EQ(one.heap.stats().blocks, 0u);
}

// A caller that sent out memory it never wrote would give the page's key away: a link to
// nowhere is the key itself.
TEST_CASE("gheap hardening: a block is handed out without the link and the mark it had") {
  many_cores one;
  gheap::heap other(one.store);
  const auto words = [](const void* block) {
    std::uintptr_t both[2];
    std::memcpy(both, block, sizeof both);
    return both[0] | both[1];
  };
  void* const first = one.heap.allocate(64); // never used before
  void* const second = one.heap.allocate(64);
  CHECK_EQ(words(first), 0u);
  CHECK_EQ(words(second), 0u);
  const auto again = [&](auto& freeing) { // both blocks: one with a link, one with none
    freeing.deallocate(first);
    freeing.deallocate(second);
    freeing.flush();
    CHECK(words(first) != 0 && words(second) != 0);
    void* const one_back = one.heap.allocate(64);
    void* const other_back = one.heap.allocate(64);
    CHECK((one_back == first && other_back == second) ||
          (one_back == second && other_back == first));
    CHECK_EQ(words(first), 0u);
    CHECK_EQ(words(second), 0u);
  };
  again(one.heap);
  again(other);
  one.heap.deallocate(first);
  one.heap.deallocate(second);
}
