// A jukebox counts its coins and remembers its volume, on a small card with FAT and on a large one
// with exFAT. The program is the same. The cards are pieces of memory here.
#include <array>
#include <cstddef>
#include <cstdio>
#include <string_view>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exfat/drive.hpp>
#include <vtr/fat/drive.hpp>

using card_type = vtr::block::memory_device<>;

// Names that no other program gives a file.
constexpr const char* coins = "/jukebox-coins.txt";
constexpr const char* settings = "/jukebox-settings.txt";

vtr::task<void> evening(auto& drive, const char* card) {
  try {
    co_await drive.append(coins, "20:15 one coin\n"); // a line at the end
    co_await drive.append(coins, "20:40 two coins\n");
    co_await drive.keep(settings, "volume 7\n"); // the whole file, new
    co_await drive.keep(settings, "volume 4\n");

    std::array<char, 1000> memory;
    const auto text = co_await drive.load(settings, memory); // nothing when there is no such file
    const std::string_view now = text.value_or("no settings\n");
    std::printf("%s: %.*s", card, static_cast<int>(now.size()), now.data());
  } catch (const vtr::failure& e) {
    std::printf("%s: %s\n", card, e.what());
  }
}

int main() {
  std::vector<std::byte> small(1 << 20), large(1 << 20);
  card_type small_card({.volatile_cache = false}, small, {}, {});
  card_type large_card({.volatile_cache = false}, large, {}, {});

  vtr::fat::drive fat(small_card, {.ours = coins});
  vtr::exfat::drive exfat(large_card, {.ours = coins});
  vtr::exec::run(fat.erase_and_format(), small_card); // as a card comes from the shop
  vtr::exec::run(exfat.erase_and_format(), large_card);

  vtr::exec::run(evening(fat, "FAT"), small_card);
  vtr::exec::run(evening(exfat, "exFAT"), large_card);

  vtr::fat::drive wrong(large_card, {.ours = coins});
  vtr::exec::run(evening(wrong, "exFAT, with a drive for FAT"), large_card);
}
