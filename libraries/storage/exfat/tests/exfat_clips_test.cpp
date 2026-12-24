// The guide's camera (examples/exfat_first.cpp): a clip that has its name is whole, whenever the
// power goes, and no clip takes another's place.
#include <algorithm>
#include <map>
#include <vtr/exfat/check.hpp>
#include <vtr/testing/testing.hpp>

#define main guide_main
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wreturn-type" // only main() may end without a return
#include "../examples/exfat_first.cpp"
#pragma GCC diagnostic pop
#undef main

namespace {

struct test_card {
  explicit test_card(std::vector<std::byte> content) : memory(std::move(content)) {}
  std::vector<std::byte> memory;
  std::vector<std::byte> cache = std::vector<std::byte>(memory.size());
  std::vector<std::byte> log = std::vector<std::byte>(65536);
  card_type card{{}, memory, cache, log};
};

struct memory_of_a_volume {
  std::vector<std::byte> sectors = std::vector<std::byte>(8 * 512);
  std::vector<std::uint32_t> letters = std::vector<std::uint32_t>(exfat::upcase_room);
};

vtr::task<void> note_success(vtr::task<void> work, bool& worked) {
  try {
    co_await std::move(work);
    worked = true;
  } catch (const std::bad_expected_access<exfat::error>&) { // as when the power goes
  }
}

bool run(card_type& card, vtr::task<void> work) {
  bool worked = false;
  vtr::start_detached(note_success(std::move(work), worked));
  while (card.poll()) {
  }
  return worked;
}

// A card whose free clusters hold another file's bytes.
vtr::task<void> used_card(card_type& card) {
  memory_of_a_volume memory;
  volume_type volume;
  (co_await exfat::format(card, memory.sectors)).value();
  (co_await volume.mount(card, memory.sectors, memory.letters)).value();
  (co_await volume.mkdir("/Clips")).value();
  std::vector<std::byte> bytes(20'000, std::byte{0xee});
  exfat::file old = (co_await volume.open("/old", {.create = true})).value();
  for (int i = 0; i < 20; ++i)
    co_await add(volume, old, bytes);
  (co_await volume.remove("/old")).value();
  (co_await volume.unmount()).value();
}

vtr::task<void> mount_and_repair(volume_type& volume, card_type& card, memory_of_a_volume& memory) {
  (co_await volume.mount(card, memory.sectors, memory.letters)).value();
  if (!volume.needs_repair())
    co_return;
  std::vector<std::uint64_t> bitmap(exfat::repair_bitmap_words(volume.geometry()));
  (co_await exfat::repair(volume, bitmap)).value();
}

// Films clips of `seconds`, all under one name; `finished` counts those that have got it.
vtr::task<void> film_all(card_type& card, std::vector<int> seconds, int& finished) {
  memory_of_a_volume memory;
  volume_type volume;
  co_await mount_and_repair(volume, card, memory);
  for (const int length : seconds) {
    co_await film(volume, "a fox", length);
    ++finished;
  }
  (co_await volume.unmount()).value();
}

// The seconds of each clip with a name, -1 for one that is not whole.
vtr::task<void> look(card_type& card, std::map<std::string, int>& out) {
  memory_of_a_volume memory;
  volume_type volume;
  co_await mount_and_repair(volume, card, memory);
  const exfat::file directory = (co_await volume.open("/Clips")).value();
  exfat::dir_cursor place = volume.list(directory);
  std::vector<std::string> names;
  while (const auto entry = co_await volume.next(place))
    names.emplace_back(entry->name_view());
  std::vector<std::byte> bytes(20'000);
  for (const std::string& name : names) {
    if (name == "unfinished")
      continue;
    exfat::file clip = (co_await volume.open("/Clips/" + name)).value();
    bool whole = clip.size % bytes.size() == 0;
    for (std::uint64_t at = 0; whole && at < clip.size; at += bytes.size()) {
      const auto got = (co_await volume.read(clip, at, vtr::lease::borrow(bytes))).first;
      whole = got.value() == bytes.size() &&
              std::ranges::all_of(bytes, [](std::byte b) { return b == std::byte{0x5a}; });
    }
    out[name] = whole ? static_cast<int>(clip.size / bytes.size()) : -1;
  }
}

} // namespace

TEST_CASE("exfat clips: three clips under one name are three files") {
  test_card test(std::vector<std::byte>(1 << 20));
  REQUIRE(run(test.card, used_card(test.card)));
  int finished = 0;
  REQUIRE(run(test.card, film_all(test.card, {3, 9, 1}, finished)));
  std::map<std::string, int> clips;
  REQUIRE(run(test.card, look(test.card, clips)));
  const std::map<std::string, int> expected = {
      {"a fox.mov", 3}, {"a fox (2).mov", 9}, {"a fox (3).mov", 1}};
  CHECK(clips == expected);
}

TEST_CASE("exfat clips: a clip that has its name is whole, whenever the power goes, and the camera "
          "goes on") {
  test_card before(std::vector<std::byte>(1 << 20));
  REQUIRE(run(before.card, used_card(before.card)));
  int cuts = 0;
  for (unsigned draw = 0;; ++draw) { // four draws of the damage at each write
    const unsigned write = 1 + draw / 4;
    test_card test(before.memory);
    int finished = 0, ignored = 0;
    test.card.cut_power_after_writes(write, {.seed = draw, .keep = false, .lose = false});
    run(test.card, film_all(test.card, {4, 6}, finished));
    if (test.card.powered())
      break;
    ++cuts;
    test.card.power_on();
    std::map<std::string, int> clips;
    REQUIRE(run(test.card, look(test.card, clips)));
    CHECK(clips.size() >= static_cast<std::size_t>(finished));
    CHECK(!clips.contains("a fox.mov") || clips["a fox.mov"] == 4);
    CHECK(!clips.contains("a fox (2).mov") || clips["a fox (2).mov"] == 6);

    const std::size_t had = clips.size();
    REQUIRE(run(test.card, film_all(test.card, {2}, ignored)));
    clips.clear();
    REQUIRE(run(test.card, look(test.card, clips)));
    CHECK_EQ(clips.size(), had + 1);
    CHECK_EQ(clips[had == 0 ? "a fox.mov" : "a fox (" + std::to_string(had + 1) + ").mov"], 2);
  }
  CHECK(cuts > 50);
}
