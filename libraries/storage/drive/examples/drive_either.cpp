// Writes lines to the card that somebody puts in, whether it has FAT or exFAT. A card with
// something else is left as it is, and the program says what is on it.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exfat/drive.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/partition/build.hpp>

using card_type = vtr::block::memory_device<>;

// guide: either
constexpr const char* log = "/orchard-gate.csv"; // a name that no other program gives a file

// Whether the card is one for exFAT, by what the drive for FAT says of it. It only reads.
vtr::task<bool> is_for_exfat(auto& fat_drive) {
  try {
    co_await fat_drive.open({.read_only = true});
  } catch (const vtr::invalid_argument& e) {
    if (e.is(vtr::drive::error::other_exfat) || e.is(vtr::drive::error::other_partitions))
      co_return true;
    throw; // exFAT would not help
  }
  co_await fat_drive.close();
  co_return false;
}

// Does `work` with the drive that fits the card: the one that has our log, or else the first.
vtr::task<void> with_drive(auto& card, auto work) {
  vtr::fat::drive small(card, {.ours = log});
  vtr::exfat::drive large(card, {.ours = log});
  bool use_large = co_await large.holds(log);
  if (!use_large)
    use_large = co_await is_for_exfat(small);
  if (use_large)
    co_await work(large);
  else
    co_await work(small);
}

vtr::task<void> write_down(auto& card, std::string_view line) {
  co_await with_drive(card, [line](auto& drive) { return drive.append(log, line); });
}

// Only when a person has said that the card is theirs. It erases nothing.
vtr::task<void> it_is_mine(auto& card) {
  co_await with_drive(card, [](auto& drive) { return drive.repair(); });
}
// guide: end

vtr::task<void> gate(card_type& card, const char* name) {
  try {
    co_await write_down(card, "06:10,open\n");
    co_await write_down(card, "21:45,closed\n");
    std::printf("%s: written\n", name);
  } catch (const vtr::failure& e) {
    std::printf("%s: %s\n", name, e.what());
  }
}

struct test_card {
  explicit test_card(std::size_t size = 4 << 20) : memory(size) {}
  std::vector<std::byte> memory;
  card_type card{{.volatile_cache = false}, memory, {}, {}};
};

// A card as it comes from the shop: a table, and the volume in each of its partitions.
template <std::size_t Count>
void divide(test_card& card, const test_card& volume, std::uint8_t type) {
  const auto blocks = static_cast<std::uint32_t>(volume.memory.size() / 512);
  std::array<vtr::partition::mbr_entry, Count> parts;
  for (std::uint32_t first = blocks; auto& part : parts) {
    part = {.type = type, .first = first, .count = blocks};
    std::memcpy(card.memory.data() + std::size_t{first} * 512, volume.memory.data(),
                volume.memory.size());
    first += blocks;
  }
  vtr::partition::build_mbr(std::span(card.memory).first(512), parts, 0x6a7e);
}

int main() {
  test_card fat(1 << 20), exfat(1 << 20), sold, two, pulled, blank, other;
  vtr::fat::drive small(fat.card);
  vtr::exfat::drive large(exfat.card);
  vtr::exec::run(small.erase_and_format(), fat.card);
  vtr::exec::run(large.erase_and_format(), exfat.card);
  divide<1>(sold, exfat, 0x07);
  divide<2>(two, fat, 0x06);
  divide<1>(pulled, fat, 0x06);
  std::memcpy(other.memory.data(), "a film", 6);

  vtr::exec::run(gate(fat.card, "FAT"), fat.card);
  vtr::exec::run(gate(exfat.card, "exFAT"), exfat.card);
  vtr::exec::run(gate(sold.card, "exFAT, in a partition"), sold.card);
  vtr::exec::run(gate(two.card, "FAT twice"), two.card);
  vtr::exec::run(gate(blank.card, "a new card"), blank.card);
  vtr::exec::run(gate(other.card, "somebody's films"), other.card);

  pulled.card.cut_power_after_writes(2, {.seed = 1}); // before the log is on it
  vtr::exec::run(gate(pulled.card, "pulled out"), pulled.card);
  pulled.card.power_on();
  vtr::exec::run(gate(pulled.card, "put in again"), pulled.card);
  vtr::exec::run(it_is_mine(pulled.card), pulled.card);
  vtr::exec::run(gate(pulled.card, "\"it is mine\""), pulled.card);
}
