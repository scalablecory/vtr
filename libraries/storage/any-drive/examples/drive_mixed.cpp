// What a drive says of the cards that people bring: with FAT, with exFAT, in partitions, new, full
// of something else, and pulled out during the very first line.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/partition/build.hpp>

using card_type = vtr::block::memory_device<>;

constexpr const char* log = "/orchard-gate.csv"; // a name that no other program gives a file

vtr::task<void> gate(card_type& card, const char* name) {
  vtr::any_drive drive(card, {.ours = log});
  try {
    co_await drive.append(log, "06:10,open\n");
    co_await drive.append(log, "21:45,closed\n");
    std::printf("%s: written\n", name);
  } catch (const vtr::failure& e) {
    std::printf("%s: %s\n", name, e.what());
  }
}

// guide: person
// Only when a person has said that the card is theirs. It erases nothing.
vtr::task<void> it_is_mine(auto& drive) {
  try {
    co_await drive.repair();
  } catch (const vtr::failure& e) {
    std::printf("not repaired: %s\n", e.what());
  }
}

// Only when a person has said that the card may be erased.
vtr::task<void> make_new(auto& drive) {
  try {
    co_await drive.erase_and_format({.label = "ORCHARD"});
  } catch (const vtr::failure& e) {
    std::printf("not formatted: %s\n", e.what());
  }
}
// guide: end

struct test_card {
  explicit test_card(std::size_t size = 4 << 20) : memory(size) {}
  std::vector<std::byte> memory;
  card_type card{{.volatile_cache = false}, memory, {}, {}};
};

struct part {
  std::uint8_t type;
  const test_card* volume;
};
// A card with a partition table, and a volume in each of the partitions.
template <std::size_t Count>
bool divide(test_card& card, const std::array<part, Count>& parts) {
  std::array<vtr::partition::mbr_entry, Count> entries;
  std::uint32_t first = 2048;
  for (std::size_t i = 0; i < Count; ++i) {
    const std::vector<std::byte>& volume = parts[i].volume->memory;
    const auto blocks = static_cast<std::uint32_t>(volume.size() / 512);
    entries[i] = {.type = parts[i].type, .first = first, .count = blocks};
    std::memcpy(card.memory.data() + std::size_t{first} * 512, volume.data(), volume.size());
    first += blocks;
  }
  return vtr::partition::build_mbr(std::span(card.memory).first(512), entries, 0x6a7e);
}

int main() {
  test_card fat(1 << 20), exfat(1 << 20), sold, both, pulled, blank, other;
  vtr::fat::drive small(fat.card);
  vtr::exfat::drive large(exfat.card);
  vtr::exec::run(small.erase_and_format(), fat.card);
  vtr::exec::run(large.erase_and_format(), exfat.card);
  const part a_fat{0x06, &fat}, an_exfat{0x07, &exfat};
  if (!divide(sold, std::array{an_exfat}) || !divide(both, std::array{a_fat, an_exfat}) ||
      !divide(pulled, std::array{a_fat}))
    return 1;
  std::memcpy(other.memory.data(), "a film", 6);

  vtr::exec::run(gate(fat.card, "FAT"), fat.card);
  vtr::exec::run(gate(exfat.card, "exFAT"), exfat.card);
  vtr::exec::run(gate(sold.card, "exFAT, in a partition"), sold.card);
  vtr::exec::run(gate(both.card, "one of each"), both.card);
  vtr::exec::run(gate(other.card, "somebody's films"), other.card);
  vtr::exec::run(gate(blank.card, "a new card"), blank.card);
  vtr::any_drive new_one(blank.card, {.ours = log});
  vtr::exec::run(make_new(new_one), blank.card);
  vtr::exec::run(gate(blank.card, "after make_new()"), blank.card);

  pulled.card.cut_power_after_writes(2, {.seed = 1}); // before the log is on it
  vtr::exec::run(gate(pulled.card, "pulled out"), pulled.card);
  pulled.card.power_on();
  vtr::exec::run(gate(pulled.card, "put in again"), pulled.card);
  vtr::any_drive theirs(pulled.card, {.ours = log});
  vtr::exec::run(it_is_mine(theirs), pulled.card);
  vtr::exec::run(gate(pulled.card, "after it_is_mine()"), pulled.card);
}
