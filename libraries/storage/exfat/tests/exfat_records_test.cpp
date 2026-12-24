// The guide's recorder (examples/exfat_power.cpp) on a card with clusters of 128 KB, where a torn
// entry gives a recording 127 whole records of one that was deleted. A start cuts them off, also
// when another machine repaired the card first, or a start lost its power after the repair.
#include <vtr/testing/testing.hpp>

#define main guide_main
#if defined(__GNUC__) && !defined(__clang__) // its lambdas are in no header that others include
#pragma GCC diagnostic ignored "-Wsubobject-linkage"
#endif
#include "../examples/exfat_power.cpp"
#undef main

namespace {

// Each record fills a sector, the first together with the recording's head: an old one behind the
// recording is then whole, and only the checksum before it tells it from one of the recording.
constexpr std::uint64_t sector = 512;
std::string text(std::string_view who, int i) {
  std::string data = std::string(who) + " " + std::to_string(i);
  data.resize(sector - sizeof(record_head) - (i == 1 ? sizeof(head) : 0), '.');
  return data;
}

vtr::task<void> write(volume_type& volume, std::string_view who, int records, int& safe) {
  recording to{(co_await volume.open(path_of(1), {.create = true, .exclusive = true})).value()};
  head top{1, static_cast<std::uint32_t>(who.size())};
  const auto bytes = std::as_writable_bytes(std::span(&top, 1));
  co_await add(volume, to.file, bytes);
  to.last = checksum(0, bytes);
  for (int i = 1; i <= records; ++i) {
    co_await append(volume, to, text(who, i));
    (co_await volume.sync()).value();
    safe = i;
  }
}

vtr::task<void> a_deleted_recording(card_type& card) {
  memory_of_a_volume memory;
  (co_await exfat::format(card, memory.sectors, {.sectors_per_cluster = 256})).value();
  volume_type volume;
  co_await start(volume, card, memory.sectors, memory.letters);
  int safe = 0;
  co_await write(volume, "deleted", 400, safe);
  (co_await volume.remove(path_of(1))).value();
  (co_await volume.unmount()).value();
}

vtr::task<void> recording_begins(card_type& card, int& safe) {
  memory_of_a_volume memory;
  volume_type volume;
  co_await start(volume, card, memory.sectors, memory.letters);
  co_await write(volume, "own", 150, safe);
}

vtr::task<void> only_start(card_type& card) {
  memory_of_a_volume memory;
  volume_type volume;
  co_await start(volume, card, memory.sectors, memory.letters);
  (co_await volume.unmount()).value();
}

// As a PC would, which knows nothing of records.
vtr::task<void> another_machine_repairs(card_type& card) {
  memory_of_a_volume memory;
  volume_type volume;
  (co_await volume.mount(card, memory.sectors, memory.letters)).value();
  std::vector<std::uint64_t> bitmap(exfat::repair_bitmap_words(volume.geometry()));
  (co_await exfat::repair(volume, bitmap)).value();
  (co_await volume.unmount()).value();
}

// What the file holds, whatever a reader of records makes of it: how many records of each.
struct contents {
  int own = 0, deleted = 0;
  bool whole = true; // and nothing else, in the right order
};
vtr::task<void> look_inside(card_type& card, contents& out) {
  memory_of_a_volume memory;
  volume_type volume;
  (co_await volume.mount(card, memory.sectors, memory.letters, {.read_only = true})).value();
  exfat::file file = (co_await volume.open(path_of(1), {.write = false})).value();
  std::string data(sector, ' ');
  std::uint64_t at = 0;
  for (; file.size - at >= sector; at += sector) {
    co_await read_at(volume, file, at, std::as_writable_bytes(std::span(data)));
    const int next = out.own + out.deleted + 1;
    const std::string_view said =
        std::string_view(data).substr(sizeof(record_head) + (next == 1 ? sizeof(head) : 0));
    if (said == text("own", next) && out.deleted == 0)
      ++out.own;
    else if (said == text("deleted", next))
      ++out.deleted;
    else
      out.whole = false;
  }
  out.whole = out.whole && at == file.size;
}

contents look(card_type& card) {
  contents out;
  REQUIRE(run(card, look_inside(card, out)));
  return out;
}

constexpr vtr::block::power_faults half_done(std::uint64_t seed) {
  return {.seed = seed, .keep = false, .lose = false};
}

struct torn_card {
  std::vector<std::byte> memory;
  int safe = 0;
};

// Three cards with 127 records of the deleted recording in the new one. Few cuts do that: only
// where a length grows past 64 KB. These were found among 6000 seeds.
const std::vector<torn_card>& torn_cards() {
  static const std::vector<torn_card> cards = [] {
    test_card before(std::vector<std::byte>(2 << 20));
    REQUIRE(run(before.card, a_deleted_recording(before.card)));
    std::vector<torn_card> found;
    for (const std::uint64_t seed : {2322u, 3090u, 4641u}) {
      test_card test(before.memory);
      int safe = 0;
      test.card.cut_power_after_writes(258,half_done(seed));
      run(test.card, recording_begins(test.card, safe));
      REQUIRE(!test.card.powered());
      test.card.power_on();
      found.push_back({test.memory, safe});
    }
    return found;
  }();
  return cards;
}

void check_after_a_start(test_card& test, int safe) {
  REQUIRE(run(test.card, only_start(test.card)));
  const contents now = look(test.card);
  CHECK(now.whole);
  CHECK_EQ(now.deleted, 0);
  CHECK(now.own >= safe);
}

} // namespace

TEST_CASE("exfat records: a repaired recording has 127 records of a deleted one behind its own, and "
          "a start cuts them off") {
  for (const torn_card& torn : torn_cards()) {
    test_card test(torn.memory);
    REQUIRE(run(test.card, another_machine_repairs(test.card)));
    const contents repaired = look(test.card);
    CHECK(repaired.whole);
    CHECK_EQ(repaired.deleted, 127);
    CHECK(repaired.own >= torn.safe);

    test_card other(torn.memory);
    check_after_a_start(other, torn.safe);
  }
}

TEST_CASE("exfat records: a start cuts them off a card that another machine repaired") {
  for (const torn_card& torn : torn_cards()) {
    test_card test(torn.memory);
    REQUIRE(run(test.card, another_machine_repairs(test.card)));
    check_after_a_start(test, torn.safe);
  }
}

TEST_CASE("exfat records: a start cuts them off when the one before it lost its power at any of its "
          "writes") {
  for (const torn_card& torn : torn_cards()) {
    int cuts = 0;
    for (unsigned write = 1;; ++write) {
      test_card test(torn.memory);
      test.card.cut_power_after_writes(write, half_done(write));
      run(test.card, only_start(test.card));
      if (test.card.powered())
        break;
      ++cuts;
      test.card.power_on();
      check_after_a_start(test, torn.safe);
    }
    CHECK(cuts >= 3); // the repair, the shorter file, its clusters
  }
}
