// Settings that survive a power cut, and the test that shows it: the power goes during each
// write to the card, in many ways, and afterwards the settings are the old or the new ones.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/partition/crc32.hpp>

namespace fat = vtr::fat;
using card_type = vtr::block::legacy::memory_device<>;
using volume_type = fat::volume<card_type>;

// Makes a card ready for writing. If the power went while it was in use, it is repaired first.
vtr::task<void> start(volume_type& volume, card_type& card, std::span<std::byte> sectors) {
  (co_await volume.mount(card, sectors)).value();
  if (volume.needs_repair()) {
    std::vector<std::uint64_t> bitmap(fat::repair_bitmap_words(volume.geometry()));
    (co_await fat::repair(volume, bitmap, {.on_shared = fat::shared_clusters::copy})).value();
  }
}

// guide: settings
// Two files take turns, so that the one with the settings in force is never written to. Each
// begins with a checksum of the rest, and with the number of the save that wrote it.
struct header {
  std::uint32_t checksum = 0, number = 0;
};
struct settings {
  std::uint32_t number = 0; // 0: none were ever saved
  std::string text;
};
constexpr std::array places{"/settings.a", "/settings.b"};
constexpr std::uint32_t longest = 4096; // a damaged file may claim any size

std::uint32_t checksum(std::span<const std::byte> file) {
  return vtr::partition::crc32(file.subspan(sizeof(header::checksum)));
}

// What is in one of the two files, or nothing when it is missing or half written. A card that
// does not answer is neither: this throws, or save() would take the other file's place.
vtr::task<settings> look(volume_type& volume, const char* place) {
  auto file = co_await volume.open(place, {.write = false});
  if (!file && file.error() == fat::error::not_found)
    co_return settings{};
  if (file.value().size < sizeof(header) || file->size > longest)
    co_return settings{};
  std::vector<std::byte> bytes(file->size);
  (co_await volume.read(*file, 0, vtr::lease::borrow(bytes))).first.value();
  header head;
  std::memcpy(&head, bytes.data(), sizeof head);
  if (head.checksum != checksum(bytes))
    co_return settings{};
  const auto text = std::span(bytes).subspan(sizeof head);
  co_return settings{head.number, {reinterpret_cast<const char*>(text.data()), text.size()}};
}

vtr::task<settings> load(volume_type& volume) {
  settings first = co_await look(volume, places[0]);
  settings second = co_await look(volume, places[1]);
  co_return first.number > second.number ? std::move(first) : std::move(second);
}

vtr::task<void> save(volume_type& volume, std::string text) {
  if (text.size() > longest - sizeof(header))
    throw std::length_error("too many settings");
  const settings in_force = co_await load(volume);
  header head{.number = in_force.number + 1};
  std::vector<std::byte> bytes(sizeof head + text.size());
  std::memcpy(bytes.data(), &head, sizeof head);
  std::memcpy(bytes.data() + sizeof head, text.data(), text.size());
  head.checksum = checksum(bytes);
  std::memcpy(bytes.data(), &head, sizeof head);

  const char* place = places[head.number % 2]; // not the file with the settings in force
  auto file = (co_await volume.open(place, {.create = true, .truncate = true})).value();
  vtr::lease whole = vtr::lease::borrow(bytes);
  whole.commit(static_cast<std::uint32_t>(bytes.size()));
  (co_await volume.write(file, 0, std::move(whole))).first.value();
  (co_await volume.sync()).value(); // from here on the new ones are in force
}
// guide: end

constexpr std::uint64_t none = ~std::uint64_t{0};

// With a block that cannot be read once the volume is mounted.
vtr::task<void> save_on(card_type& card, std::string text, std::uint64_t bad_block = none) {
  std::vector<std::byte> sectors(8 * 512);
  volume_type volume;
  co_await start(volume, card, sectors);
  if (bad_block != none)
    card.fail_reads(bad_block, 1);
  co_await save(volume, std::move(text));
  (co_await volume.unmount()).value();
}

vtr::task<void> load_from(card_type& card, std::string& text) {
  std::vector<std::byte> sectors(8 * 512);
  volume_type volume;
  co_await start(volume, card, sectors);
  text = (co_await load(volume)).text;
  (co_await volume.unmount()).value();
}

vtr::task<void> new_card(card_type& card) {
  std::vector<std::byte> sectors(8 * 512);
  (co_await fat::format(card, sectors)).value();
}

// guide: test
// A card in memory. When its power goes, it forgets or garbles what it has not flushed.
struct test_card {
  explicit test_card(std::vector<std::byte> content) : memory(std::move(content)) {}
  std::vector<std::byte> memory;
  std::vector<std::byte> cache = std::vector<std::byte>(memory.size());
  std::vector<std::byte> log = std::vector<std::byte>(65536); // for the unflushed writes
  card_type card{{}, memory, cache, log};
};

vtr::task<void> note_success(vtr::task<void> work, bool& worked) {
  try {
    co_await std::move(work);
    worked = true;
  } catch (const std::bad_expected_access<fat::error>&) { // as when the power goes
  }
}

bool run(card_type& card, vtr::task<void> work) {
  bool worked = false;
  vtr::start_detached(note_success(std::move(work), worked));
  while (card.poll()) {
  }
  return worked;
}

// What the card holds after some trouble.
struct outcomes {
  int old_ones = 0, new_ones = 0, neither = 0;

  void look_at(card_type& card) {
    std::string text;
    run(card, load_from(card, text));
    ++(text == "volume=11" ? old_ones : text == "volume=20" ? new_ones : neither);
  }
  void print(const char* trouble) const {
    std::printf("%d %s: the old settings %d times, the new ones %d, neither %d\n",
                old_ones + new_ones + neither, trouble, old_ones, new_ones, neither);
  }
};

outcomes cut_the_power(const std::vector<std::byte>& before) {
  outcomes seen;
  for (unsigned write = 1;; ++write)             // the power goes during this write
    for (unsigned seed = 0; seed < 50; ++seed) { // and this decides what it leaves
      test_card test(before);
      test.card.cut_power_after_writes(write, {.seed = seed * 1000 + write});
      run(test.card, save_on(test.card, "volume=20"));
      if (test.card.powered()) // there are fewer writes than that
        return seen;
      test.card.power_on();
      seen.look_at(test.card);
    }
}

outcomes break_a_block(const std::vector<std::byte>& before) {
  outcomes seen;
  for (std::uint64_t block = 0; block < before.size() / 512; ++block) {
    if (before[block * 512] == std::byte{0}) // nothing in it
      continue;
    test_card test(before);
    run(test.card, save_on(test.card, "volume=20", block));
    test.card.fail_reads(0, 0); // it was only a moment
    seen.look_at(test.card);
  }
  return seen;
}

int main() {
  test_card before(std::vector<std::byte>(1 << 20));
  if (!run(before.card, new_card(before.card)) ||
      !run(before.card, save_on(before.card, "volume=3")) ||
      !run(before.card, save_on(before.card, "volume=11")))
    return 1;
  cut_the_power(before.memory).print("power cuts");
  break_a_block(before.memory).print("blocks that could not be read");
}
// guide: end
