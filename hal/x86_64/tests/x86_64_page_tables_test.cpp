// The page tables of the GiB below 4 GiB, where a PC has devices and may have RAM beside them:
// which pages are write-back after map_ram and map_mmio, compared with a plain list of the RAM. It
// compiles machine.cpp itself. Nothing here loads the tables into the processor: an address in them
// is only read. mmio_qemu and cached_ram_qemu show the same code at work in a machine.
#include "../src/core_setup.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x86_64/x86_64.hpp>

extern "C" {
char vtr_isr_stubs[1]; // of the image's interrupt entry; its address alone is used
}

namespace vtr::x86_64::detail {
extern std::uint64_t table_pool[32][512];
extern unsigned tables_used;
namespace {
std::uint64_t forgotten = 0; // translations dropped since the last fresh_tables
}
// In place of machine.cpp's, whose instruction faults in a process.
void forget_translation(std::uint64_t) noexcept { ++forgotten; }
} // namespace vtr::x86_64::detail

using namespace vtr;
using namespace vtr::x86_64;
namespace paging = vtr::x86_64::detail;

namespace {

constexpr std::uint64_t gib = 1ull << 30, big_page = 2ull << 20, small_page = 4096;
constexpr std::uint64_t first = 3 * gib, last = 4 * gib; // what these tests look at
constexpr std::size_t page_count = gib / small_page;
constexpr std::uint64_t present = 1, writable = 2, uncached = 16 | 8, no_execute = 1ull << 63;

// As setup_cpu begins: four GiB of one entry each, the last uncached.
void fresh_tables() {
  std::memset(paging::pml4, 0, sizeof paging::pml4);
  std::memset(paging::table_pool, 0, sizeof paging::table_pool);
  paging::tables_used = 0;
  paging::other_cores_started = false;
  for (std::uint64_t at = 0; at < 4; ++at)
    paging::map_gib(at, at == 3);
  paging::forgotten = 0;
}

// What the processor would find for the page at `at`: its frame and flags, without the bit that
// says how large the entry is. 0 when it is not mapped.
std::uint64_t entry_for(std::uint64_t at) {
  constexpr std::uint64_t huge = 128, frame_bits = ((1ull << 52) - 1) & ~0xfffull;
  const std::uint64_t* table = paging::pml4;
  for (unsigned shift = 39;; shift -= 9) {
    const std::uint64_t entry = table[(at >> shift) & 511];
    if (!(entry & present))
      return 0;
    if (shift == 12)
      return entry;
    if (shift < 39 && (entry & huge)) {
      const std::uint64_t inside = (1ull << shift) - 1;
      return (entry & frame_bits & ~inside) | (at & inside & ~0xfffull) |
             (entry & (no_execute | 0x1f));
    }
    table = reinterpret_cast<const std::uint64_t*>(entry & frame_bits);
  }
}

struct range {
  std::uint64_t start, pages;
};

// The plain list: whether each page of the GiB is to be write-back.
using page_list = std::vector<bool>;
void name(page_list& list, const range& of, bool cached) {
  for (std::uint64_t page = 0; page < of.pages; ++page) {
    const std::uint64_t at = of.start + page * small_page;
    if (at >= first && at < last)
      list[(at - first) / small_page] = cached;
  }
}

struct comparison {
  std::uint64_t cached_devices = 0; // write-back, and not RAM
  std::uint64_t slow_ram = 0;       // RAM, and uncached
  std::uint64_t otherwise = 0;      // another frame, or other rights, than at first
};
comparison compare(const page_list& ram) {
  comparison out;
  for (std::size_t page = 0; page < page_count; ++page) {
    const std::uint64_t at = first + page * small_page, entry = entry_for(at);
    const bool cached = (entry & uncached) == 0;
    out.cached_devices += cached && !ram[page];
    out.slow_ram += !cached && ram[page];
    out.otherwise += (entry & ~uncached) != (at | present | writable | no_execute);
  }
  return out;
}

class dice {
public:
  explicit dice(std::uint64_t seed) : source_(seed) {}
  std::uint64_t below(std::uint64_t limit) {
    std::uint64_t drawn = 0;
    (void)source_.fill(std::as_writable_bytes(std::span(&drawn, 1)));
    return drawn % limit;
  }

private:
  random::seeded_source source_;
};

// Ranges from a little below 3 GiB to a little over 4 GiB, some beside each other, some of them
// RAM, in any order. Many of their edges are on a border of 2 MiB.
std::vector<range> draw_ram(dice& random) {
  std::vector<range> ram;
  const bool mostly = random.below(2) == 0; // few devices, as in a machine
  for (std::uint64_t at = first - random.below(5000) * small_page; at < last + big_page;) {
    constexpr std::array<std::uint64_t, 4> most{8, 512, 20 * 512, 60'000};
    std::uint64_t pages = 1 + random.below(most[random.below(4)]);
    if (random.below(3) == 0)
      pages += (512 - ((at / small_page + pages) & 511)) & 511;
    if (random.below(mostly ? 8 : 2) != 0)
      ram.push_back({at, pages});
    at += pages * small_page;
  }
  for (std::size_t left = ram.size(); left > 1; --left)
    std::swap(ram[left - 1], ram[random.below(left)]);
  return ram;
}

} // namespace

TEST_CASE(
    "x86_64 page tables: whatever RAM is named below 4 GiB, that and nothing else is cached") {
  unsigned without_room = 0, whole = 0;
  for (std::uint64_t seed = 1; seed <= 200; ++seed) {
    dice random(seed);
    fresh_tables();
    page_list is_ram(page_count);
    std::uint64_t left = 0;
    for (const range& of : draw_ram(random)) {
      name(is_ram, of, true);
      left += map_ram(of.start, of.pages);
    }
    const comparison found = compare(is_ram);
    const bool good = found.cached_devices == 0 && found.otherwise == 0 && found.slow_ram == left &&
                      paging::tables_used <= 16;
    if (!good)
      CHECK_EQ(seed, 0u); // names the seed
    without_room += left != 0;
    whole += left == 0;
  }
  CHECK(without_room > 20);
  CHECK(whole > 20);
}

TEST_CASE("x86_64 page tables: RAM edges take half of the tables, and map_ram counts the rest") {
  fresh_tables();
  // The first table is the PDPT, the second the GiB's directory: 14 are left of the half.
  for (std::uint64_t at = 0; at < 14; ++at)
    CHECK_EQ(map_ram(first + at * big_page + small_page, 3), 0u);
  CHECK_EQ(paging::tables_used, 16u);
  CHECK_EQ(map_ram(first + 14 * big_page + small_page, 3), 3u);
  CHECK_EQ(paging::tables_used, 16u);
  // A page that has its table already, and one that is RAM throughout, need no other.
  CHECK_EQ(map_ram(first + 20 * small_page, 5), 0u);
  CHECK_EQ(map_ram(first + 20 * big_page, 512), 0u);
  CHECK_EQ(paging::tables_used, 16u);
  // The devices have the other half.
  CHECK(map_mmio(phys_addr{gib + small_page}, small_page) != nullptr);
}

TEST_CASE("x86_64 page tables: a device whose pages are uncached is mapped after other cores run") {
  unsigned beside = 0, in_a_table = 0;
  for (std::uint64_t seed = 1; seed <= 100; ++seed) {
    dice random(seed);
    fresh_tables();
    page_list is_ram(page_count);
    for (const range& of : draw_ram(random)) {
      name(is_ram, of, true);
      (void)map_ram(of.start, of.pages);
    }
    paging::other_cores_started = true;
    const unsigned tables = paging::tables_used;
    paging::forgotten = 0;
    for (std::size_t page = 1; page < page_count; ++page) {
      // The first pages after each end of RAM, as far as there is no other RAM.
      if (is_ram[page] || !is_ram[page - 1])
        continue;
      std::uint64_t pages = 1;
      const std::uint64_t most = 1 + random.below(1500);
      while (pages < most && page + pages < page_count && !is_ram[page + pages])
        ++pages;
      const std::uint64_t at = first + page * small_page;
      // An assertion ends the test here when a present page is to change.
      CHECK(map_mmio(phys_addr{at + 8}, pages * small_page - 8) != nullptr);
      ++beside;
      in_a_table += (at % big_page) != 0;
    }
    CHECK_EQ(paging::tables_used, tables);
    CHECK_EQ(paging::forgotten, 0u);
    CHECK_EQ(compare(is_ram).cached_devices, 0u);
  }
  CHECK(beside > 100);
  CHECK(in_a_table > 100);
}

TEST_CASE("x86_64 page tables: a device in cached memory is refused after other cores run") {
  fresh_tables();
  CHECK_EQ(map_ram(first, 100), 0u);
  // The last page of the RAM and the first after it, before other cores run: only that one changes.
  page_list is_ram(page_count);
  name(is_ram, {first, 99}, true);
  CHECK(map_mmio(phys_addr{first + 99 * small_page}, 2 * small_page) != nullptr);
  const comparison found = compare(is_ram);
  CHECK_EQ(found.cached_devices, 0u);
  CHECK_EQ(found.slow_ram, 0u);
  paging::other_cores_started = true;
  const auto [refused, says] = testing::panics_with(
      [] { (void)map_mmio(phys_addr{first + 98 * small_page}, 2 * small_page); });
  CHECK(refused);
  CHECK(says.contains("other_cores_started"));
}
