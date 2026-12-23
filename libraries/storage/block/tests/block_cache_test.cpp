// sector_cache.hpp: which slot a full cache gives up, and that a step which needs several
// sectors at once gets them all, whatever the cache holds.
#include <vtr/block/sector_cache.hpp>
#include <vtr/testing/testing.hpp>

#include <array>
#include <cstdint>
#include <initializer_list>
#include <span>

using namespace vtr;

namespace {

enum class holds : std::uint8_t { data, table };
using entry = block::cached_sector<holds>;

constexpr entry made(std::uint64_t age, bool changed, holds what = holds::data) {
  return {.lba = 100 + age, .age = age, .content = what, .valid = true, .dirty = changed};
}

std::size_t slot(std::span<const entry> cache) { return block::slot_to_reuse(cache); }

// A cache of `Slots` dirty sectors of `what`, from which a step reads `needs` others: it stops at
// the first that is missing, which is then loaded, and runs again. Returns the loads, 20 when
// it never had all.
template <std::size_t Slots>
int loads(std::initializer_list<std::uint64_t> needs, holds what) {
  std::array<entry, Slots> cache;
  std::uint64_t clock = 0;
  for (entry& e : cache)
    e = made(++clock, true, what);
  for (int n = 0; n < 20; ++n) {
    bool all = true;
    for (const std::uint64_t lba : needs) {
      bool hit = false;
      for (entry& e : cache)
        if (e.lba == lba) {
          e.age = ++clock;
          hit = true;
        }
      if (!hit) {
        cache[slot(cache)] = {.lba = lba, .age = ++clock, .valid = true};
        all = false;
        break;
      }
    }
    if (all)
      return n;
  }
  return 20;
}

} // namespace

TEST_CASE("block: the slot given up is an unused, clean, data or metadata one, the oldest of its "
          "class, but none of the three used last") {
  const entry table = made(1, true, holds::table), data = made(2, true), clean = made(4, false),
              older = made(3, false);
  const entry last[3] = {made(7, false), made(9, false), made(8, false)};
  CHECK_EQ(slot(std::array{last[0], table, entry{}, older, last[1]}), 2u);
  // Clean before dirty, whatever the ages, and the older of two clean ones.
  CHECK_EQ(slot(std::array{table, last[0], data, clean, last[1], older, last[2]}), 5u);
  CHECK_EQ(slot(std::array{table, last[0], clean, data, last[1], last[2]}), 2u);
  // Then file data; fresh is file data, whatever it holds.
  CHECK_EQ(slot(std::array{last[0], table, last[1], data, last[2]}), 3u);
  entry fresh = made(3, true, holds::table);
  fresh.fresh = true;
  CHECK_EQ(slot(std::array{table, last[0], last[1], fresh, last[2]}), 3u);
  // Then metadata, the oldest. The clean ones stay: a step under way may need them all.
  CHECK_EQ(slot(std::array{last[0], made(3, true, holds::table), last[1], last[2], table}), 4u);
  CHECK_EQ(slot(std::array{last[0], last[1], table, last[2]}), 2u);
}

TEST_CASE("block: a step gets up to four sectors at once, a load for each, from a dirty cache") {
  for (const holds what : {holds::data, holds::table}) {
    CHECK_EQ((loads<4>({1, 2}, what)), 2);
    CHECK_EQ((loads<4>({1, 2, 3, 4}, what)), 4);
    CHECK_EQ((loads<16>({1, 2}, what)), 2);
    CHECK_EQ((loads<16>({1, 2, 3, 4}, what)), 4);
  }
  // Five do not fit in the smallest cache: the model shows a step that never ends.
  CHECK_EQ((loads<4>({1, 2, 3, 4, 5}, holds::data)), 20);
}
