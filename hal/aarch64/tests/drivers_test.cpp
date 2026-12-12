// Host tests of hal/aarch64's portable parts: the identity page tables (descriptor
// encoding, block sizes, splits, unmapping, the pool running out). The GICv2 and PL011
// drivers are hal/arm's (tests/arm_test.cpp there).
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/aarch64/page_tables.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using aarch64::identity_map;
using aarch64::mapping;
using aarch64::memory;

namespace {
constexpr std::uint64_t GiB = 1ull << 30, MiB = 1ull << 20, KiB = 1ull << 10;

// alignas on the element type: std::vector honours over-alignment with operator new
// (C++17), so each table is 4 KiB aligned.
struct alignas(4096) aligned_table {
  aarch64::table t;
};
struct aligned_pool {
  explicit aligned_pool(std::size_t n) : tables(n) {}
  std::vector<aligned_table> tables;
  std::span<aarch64::table> span() {
    return {reinterpret_cast<aarch64::table*>(tables.data()), tables.size()};
  }
};
} // namespace

TEST_CASE("aarch64 page tables: descriptors carry type, permissions and the access flag") {
  const auto ram = identity_map::encode(0x40000000, {memory::normal, true, false}, 1);
  CHECK((ram & 1) == 1);                // valid
  CHECK((ram & 2) == 0);                // a block at level 1
  CHECK(((ram >> 2) & 7) == 3);         // MAIR index 3, write-back
  CHECK((ram & aarch64::pte::af) != 0); // no access-flag faults
  CHECK((ram & aarch64::pte::sh_inner) == aarch64::pte::sh_inner);
  CHECK((ram & aarch64::pte::pxn) != 0); // not executable
  CHECK((ram & aarch64::pte::uxn) != 0); // never at EL0
  CHECK((ram & aarch64::pte::ro) == 0);
  CHECK((ram & aarch64::pte::addr_mask) == 0x40000000u);
  const auto text = identity_map::encode(0x40001000, {memory::normal, false, true}, 3);
  CHECK((text & 2) == 2); // a page at level 3
  CHECK((text & aarch64::pte::pxn) == 0);
  CHECK((text & aarch64::pte::ro) != 0);
  // Device memory never executes, whatever the request says.
  const auto dev = identity_map::encode(0x09000000, {memory::device, true, true}, 3);
  CHECK((dev & aarch64::pte::pxn) != 0);
  CHECK(((dev >> 2) & 7) == 4);
  CHECK(identity_map::decode(text) == mapping{memory::normal, false, true});
  // The MAIR layout keeps EDK2's first four indexes.
  CHECK((aarch64::mair_value & 0xff) == 0x00);
  CHECK(((aarch64::mair_value >> 24) & 0xff) == 0xff);
  CHECK(((aarch64::mair_value >> 32) & 0xff) == 0x04);
}

TEST_CASE("aarch64 page tables: the largest blocks that fit, and exact edges") {
  aligned_pool p(16);
  identity_map m(p.span());
  // RAM at 1 GiB, 1 GiB + 6 MiB + 8 KiB long: one 1 GiB block, three 2 MiB blocks, two pages.
  const std::uint64_t start = GiB, end = 2 * GiB + 6 * MiB + 8 * KiB;
  REQUIRE(m.map(start, end, {memory::normal, true, false}));
  CHECK_EQ(m.lookup(GiB)->level, 1u);
  CHECK_EQ(m.lookup(2 * GiB - 4096)->level, 1u);
  CHECK_EQ(m.lookup(2 * GiB)->level, 2u);
  CHECK_EQ(m.lookup(2 * GiB + 5 * MiB)->level, 2u);
  CHECK_EQ(m.lookup(2 * GiB + 6 * MiB)->level, 3u);
  CHECK_EQ(m.lookup(2 * GiB + 6 * MiB + 4 * KiB)->level, 3u);
  CHECK(!m.lookup(2 * GiB + 6 * MiB + 8 * KiB).has_value());
  CHECK(!m.lookup(GiB - 4096).has_value());
  CHECK(!m.lookup(0).has_value()); // null stays unmapped
  // Level 0, level 1 (second GiB has a table), level 2 (for the last 2 MiB), level 3.
  CHECK_EQ(m.tables_used(), 4u);
}

TEST_CASE("aarch64 page tables: changing part of a block splits it and keeps the rest") {
  aligned_pool p(16);
  identity_map m(p.span());
  REQUIRE(m.map(GiB, 2 * GiB, {memory::normal, true, false}));
  CHECK_EQ(m.tables_used(), 2u);
  // Text in the middle: read-only and executable; one page of guard unmapped.
  const std::uint64_t text = GiB + 3 * MiB + 4096, text_end = text + 3 * 4096;
  REQUIRE(m.map(text, text_end, {memory::normal, false, true}));
  REQUIRE(m.unmap(text_end, text_end + 4096));
  CHECK(m.lookup(text)->attrs == (mapping{memory::normal, false, true}));
  CHECK_EQ(m.lookup(text)->level, 3u);
  CHECK(!m.lookup(text_end).has_value());
  // Around it the old attributes, at the largest level the split left.
  CHECK(m.lookup(text - 4096)->attrs == (mapping{memory::normal, true, false}));
  CHECK_EQ(m.lookup(text - 4096)->level, 3u);
  CHECK(m.lookup(text_end + 4096)->attrs == (mapping{memory::normal, true, false}));
  CHECK_EQ(m.lookup(GiB)->level, 2u);
  CHECK_EQ(m.lookup(GiB + 100 * MiB)->level, 2u);
  CHECK(m.lookup(2 * GiB - 4096)->attrs == (mapping{memory::normal, true, false}));
  // The split keeps each address mapped to itself (M3 review M3A-7).
  for (const std::uint64_t a : {GiB, GiB + 2 * MiB + 8, text - 4096 + 12, text + 4096 + 5,
                                text_end + 4096, GiB + 100 * MiB + 77, 2 * GiB - 1})
    CHECK_EQ(m.translate(a).value_or(0), a);
  // absent_or: device registers may go where nothing is mapped, never over RAM.
  CHECK(m.absent_or(0x09000000, 0x09001000, {memory::device, true, false}));
  CHECK(!m.absent_or(GiB, GiB + 4096, {memory::device, true, false}));
  CHECK(!m.absent_or(text_end - 4096, text_end + 8192, {memory::normal, false, true}));
  CHECK(m.absent_or(text, text_end, {memory::normal, false, true}));
}

TEST_CASE("aarch64 page tables: high addresses (ECAM, 64-bit BARs) use further level-0 entries") {
  aligned_pool p(16);
  identity_map m(p.span());
  REQUIRE(m.map(0x4010000000ull, 0x4020000000ull, {memory::device, true, false})); // 256 MiB ECAM
  REQUIRE(m.map(0x8000000000ull, 0x8000004000ull, {memory::device, true, false})); // 512 GiB
  CHECK(m.lookup(0x4010000000ull)->attrs.type == memory::device);
  CHECK_EQ(m.lookup(0x4010000000ull)->level, 2u);
  CHECK(m.lookup(0x8000003000ull).has_value());
  CHECK(!m.lookup(0x8000004000ull).has_value());
}

TEST_CASE("aarch64 page tables: a window maps elsewhere, leaves guards, and refuses overlap") {
  aligned_pool p(16);
  identity_map m(p.span());
  const mapping rw{memory::normal, true, false};
  REQUIRE(m.map(GiB, 2 * GiB, rw)); // RAM, as a 1 GiB block
  const std::uint64_t window = std::uint64_t{0xff} << 40;
  // A stack of 256 KiB one page above the window's start, onto RAM at an address that is
  // page aligned but not 2 MiB aligned: pages, with the guard below left unmapped.
  const std::uint64_t phys = GiB + 3 * MiB + 4 * KiB;
  REQUIRE(m.map_window(window + 4 * KiB, window + 260 * KiB, phys, rw));
  CHECK(!m.lookup(window).has_value());
  CHECK_EQ(m.translate(window + 4 * KiB).value_or(0), phys);
  CHECK_EQ(m.translate(window + 100 * KiB + 12).value_or(0), phys + 96 * KiB + 12);
  CHECK_EQ(m.translate(window + 260 * KiB - 1).value_or(0), phys + 256 * KiB - 1);
  CHECK(!m.lookup(window + 260 * KiB).has_value());
  CHECK(m.lookup(window + 8 * KiB)->attrs == rw);
  CHECK_EQ(m.lookup(window + 8 * KiB)->level, 3u);
  // The identity map is untouched: RAM is still the same block, mapped to itself.
  CHECK_EQ(m.lookup(GiB + 3 * MiB)->level, 1u);
  CHECK_EQ(m.translate(GiB + 5 * MiB).value_or(0), GiB + 5 * MiB);
  // Both sides 2 MiB aligned: a block.
  REQUIRE(m.map_window(window + 2 * MiB, window + 4 * MiB, GiB + 8 * MiB, rw));
  CHECK_EQ(m.lookup(window + 2 * MiB)->level, 2u);
  CHECK_EQ(m.translate(window + 3 * MiB).value_or(0), GiB + 9 * MiB);
  // Unmapping a page inside that window block splits it onto the block's own target, not
  // onto the identity (M3 review M3A-9).
  REQUIRE(m.unmap(window + 3 * MiB, window + 3 * MiB + 4 * KiB));
  CHECK(!m.lookup(window + 3 * MiB).has_value());
  CHECK_EQ(m.translate(window + 2 * MiB + 12).value_or(0), GiB + 8 * MiB + 12);
  CHECK_EQ(m.translate(window + 3 * MiB + 4 * KiB).value_or(0), GiB + 9 * MiB + 4 * KiB);
  CHECK_EQ(m.translate(window + 4 * MiB - 1).value_or(0), GiB + 10 * MiB - 1);
  // A whole 2 MiB of the window onto a target that is not 2 MiB aligned: pages, each to
  // its own page of the target.
  REQUIRE(m.map_window(window + 6 * MiB, window + 8 * MiB, GiB + 10 * MiB + 4 * KiB, rw));
  CHECK_EQ(m.lookup(window + 6 * MiB)->level, 3u);
  CHECK_EQ(m.translate(window + 6 * MiB).value_or(0), GiB + 10 * MiB + 4 * KiB);
  CHECK_EQ(m.translate(window + 8 * MiB - 8).value_or(0), GiB + 12 * MiB + 4 * KiB - 8);
  // Refused, changing nothing: a page already mapped (in the window or in RAM), an
  // unaligned physical address, a target past 2^48.
  const auto used = m.tables_used();
  CHECK(!m.map_window(window + 256 * KiB, window + 264 * KiB, phys, rw));
  CHECK(!m.lookup(window + 260 * KiB).has_value());
  CHECK(!m.map_window(GiB, GiB + 4 * KiB, 0, rw));
  CHECK(!m.map_window(window + 8 * MiB, window + 12 * MiB, phys + 1, rw));
  CHECK(
      !m.map_window(window + 8 * MiB, window + 12 * MiB, identity_map::max_address - 4 * KiB, rw));
  CHECK_EQ(m.tables_used(), used);
  // An ordinary map afterwards is identity again.
  REQUIRE(m.map(4 * GiB, 4 * GiB + 2 * MiB, rw));
  CHECK_EQ(m.translate(4 * GiB + 4096).value_or(0), 4 * GiB + 4096);
}

TEST_CASE("aarch64 page tables: bad ranges and an exhausted pool are refused") {
  aligned_pool p(2);
  identity_map m(p.span());
  CHECK(!m.map(0x1000, 0x1000, {})); // empty
  CHECK(!m.map(0x1001, 0x3000, {})); // unaligned
  CHECK(!m.map(0x1000, 0x2800, {}));
  CHECK(!m.map(0, identity_map::max_address + 4096, {}));
  CHECK(!m.unmap(0x2000, 0x1000));
  // Level 0 and one level-1 table: a 1 GiB block fits, a 2 MiB one needs a third table.
  CHECK(m.map(GiB, 2 * GiB, {}));
  CHECK_EQ(m.tables_free(), 0u);
  CHECK(!m.map(2 * GiB, 2 * GiB + 2 * MiB, {}));
  CHECK(!m.absent_or(0x1001, 0x2000, {}));
  identity_map none(std::span<aarch64::table>{});
  CHECK_EQ(none.root(), 0u);
  CHECK(!none.lookup(0).has_value());
}
