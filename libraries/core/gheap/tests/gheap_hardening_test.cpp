// What the hardened policy catches: each check by its own message, so that none passes by
// another's panic, and that correct use, and blocks that look like anything, do not trip them.
#include "heap_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>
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
  using source = gheap::hardened::key_source;
  std::vector<std::uintptr_t> keys;
  for (std::uint64_t seed : {1u, 2u})
    for (std::uintptr_t heap : {0x1000u, 0x2000u}) {
      source from(gheap::hardened::seed(seed), heap);
      for (int page = 0; page < 1000; ++page)
        keys.push_back(from.next().bits);
    }
  std::sort(keys.begin(), keys.end());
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
  // To another size, with no memory for the new block: found before one is asked for, not by
  // the free that ends a move.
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
      one.deallocate(blocks[i], {1}, {2});
    one.deallocate(blocks[0], {1}, {2});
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
