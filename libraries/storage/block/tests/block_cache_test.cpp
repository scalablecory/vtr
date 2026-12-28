// sector_cache.hpp: which slot a full cache gives up, and that a step which needs several
// sectors at once gets them all, whatever the cache holds. flush_state.hpp: what a flush's
// answer makes of the sectors that were sent.
#include <vtr/block/flush_state.hpp>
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

TEST_CASE(
    "block: a sector that no flush has made safe is not clean, and is given up as a dirty one") {
  entry sent = made(1, false, holds::table), sent_data = made(2, false);
  sent.unflushed = sent_data.unflushed = true;
  const entry last[3] = {made(7, false), made(9, false), made(8, false)};
  CHECK_EQ(slot(std::array{sent, sent_data, made(5, false), last[0], last[1], last[2]}), 2u);
  CHECK_EQ(slot(std::array{sent, sent_data, last[0], last[1], last[2]}), 1u);
}

TEST_CASE("block: after a flush every sent sector is clean, and after a failed one dirty again") {
  std::array<entry, 3> cache{made(1, false), made(2, true), made(3, false)};
  cache[0].unflushed = cache[0].fresh = true; // sent
  cache[1].unflushed = cache[1].fresh = true; // sent, and changed since
  const std::span<entry> all(cache);
  block::flush_state state;
  CHECK(!state.needed());
  state.written();
  state.asked();
  state.failed(all);
  CHECK(state.needed());
  CHECK(!state.lost());
  CHECK(cache[0].dirty && cache[0].fresh && cache[0].unflushed);
  CHECK(cache[1].dirty && cache[1].fresh);
  CHECK(!cache[2].dirty);
  cache[0].dirty = false; // sent once more
  state.succeeded(all);
  CHECK(!state.needed());
  CHECK(!cache[0].dirty && !cache[0].fresh && !cache[0].unflushed);
  CHECK(cache[1].dirty && cache[1].fresh && !cache[1].unflushed);
  state.unanswered(all); // the last one was answered
  CHECK(!cache[0].dirty);
}

TEST_CASE("block: writes are lost when a flush fails after bytes have left the cache, for good") {
  std::array<entry, 1> cache{made(1, false)};
  const std::span<entry> all(cache);
  block::flush_state state;
  state.written();
  state.left_cache();
  state.succeeded(all); // they are safe
  state.failed(all);
  CHECK(!state.lost());
  state.left_cache();
  cache[0].unflushed = true;
  state.unanswered(all); // no flush was asked for
  CHECK(!state.lost());
  state.asked();
  state.unanswered(all); // its answer never came
  CHECK(state.lost());
  CHECK(!cache[0].dirty && !cache[0].unflushed); // nothing waits to be written
  state.succeeded(all);
  CHECK(state.lost());

  block::flush_state durable(false); // the device forgets no completed write
  durable.left_cache();
  durable.failed(all);
  CHECK(!durable.lost());
}

TEST_CASE("block: the list of sectors that no flush covered is in order, has none twice and ends "
          "where it is full") {
  enum class part : std::uint8_t { data, table, note, directory };
  using sector = block::cached_sector<part>;
  const auto sent = [](std::uint64_t lba, part what) {
    return sector{.lba = lba, .content = what, .valid = true, .unflushed = true};
  };
  std::array cache{sent(9, part::directory), sent(7, part::table), sent(5, part::data),
                   sent(6, part::note),      sent(3, part::table), sector{.lba = 4, .valid = true}};
  cache[5].content = part::table; // safe on the disk
  const std::span<sector> all(cache);
  std::array<std::uint64_t, 4> list{};
  std::size_t count = block::take_unflushed(all, part::note, list, 0);
  REQUIRE(count == 3);
  const std::uint64_t lbas[] = {3, 7, 9};
  for (std::size_t i = 0; i < count; ++i) {
    CHECK_EQ(block::lba_at(list[i]), lbas[i]);
    CHECK(block::kind_at<part>(list[i]) == (i == 2 ? part::directory : part::table));
  }
  CHECK_EQ(block::take_unflushed(all, part::note, list, count), 3u);
  cache = {sent(7, part::table),
           sent(9, part::directory),
           sent(8, part::directory),
           sent(1, part::table),
           sector{},
           sector{}};
  count = block::take_unflushed(all, part::note, list, count);
  REQUIRE(count == 4); // 8 is new, and 1 has no room
  const std::uint64_t then[] = {3, 7, 8, 9};
  for (std::size_t i = 0; i < count; ++i)
    CHECK_EQ(block::lba_at(list[i]), then[i]);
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
