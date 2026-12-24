// A trail camera puts its clips on a memory card. A clip gets its name when all of it is on the
// card. The card is a piece of memory here, which the program saves as camera.img at the end: a
// PC opens that file as it would the card.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <fstream>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>

namespace exfat = vtr::exfat;

using card_type = vtr::block::legacy::memory_device<>;
using volume_type = exfat::volume<card_type>;

// Adds a piece at the end of a file.
vtr::task<void> add(volume_type& volume, exfat::file& file, std::span<std::byte> piece) {
  vtr::lease bytes = vtr::lease::borrow(piece);
  bytes.commit(static_cast<std::uint32_t>(piece.size()));
  (co_await volume.write(file, file.size, std::move(bytes))).first.value();
}

// Films something, and calls the clip `path` when it is whole.
vtr::task<void> film(volume_type& volume, std::string path, int seconds) {
  exfat::file clip =
      (co_await volume.open("/Clips/unfinished", {.create = true, .truncate = true})).value();
  std::vector<std::byte> second(20'000, std::byte{0x5a}); // what the camera sees
  for (int i = 0; i < seconds; ++i)
    co_await add(volume, clip, second);
  (co_await volume.rename("/Clips/unfinished", path)).value();
}

vtr::task<void> camera(card_type& card) {
  std::vector<std::byte> sectors(8 * 512); // the volume keeps the sectors it works on here
  std::vector<std::uint32_t> letters(exfat::upcase_room); // and which letters are alike here
  volume_type volume;
  try {
    (co_await exfat::format(card, sectors, {.label = "TRAIL"})).value(); // erases the card
    (co_await volume.mount(card, sectors, letters)).value();
    volume.set_time({.year = 2026, .month = 12, .day = 24, .hour = 6}); // from your clock

    (co_await volume.mkdir("/Clips")).value();
    co_await film(volume, "/Clips/06.12 a fox at the feeder.mov", 9);
    co_await film(volume, "/Clips/07.40 Füchse, two of them.mov", 31);

    const exfat::file directory = (co_await volume.open("/clips")).value();
    exfat::dir_cursor place = volume.list(directory);
    while (const auto entry = co_await volume.next(place))
      std::printf("%7llu bytes  %s\n", static_cast<unsigned long long>(entry->size),
                  std::string(entry->name_view()).c_str());

    (co_await volume.unmount()).value(); // writes what is left: now the card may be taken out
  } catch (const std::bad_expected_access<exfat::error>& failed) {
    std::printf("the card failed: error %d\n", static_cast<int>(failed.error()));
  }
}

int main() {
  std::vector<std::byte> memory(4 << 20); // a card of 4 MiB
  card_type card({.volatile_cache = false}, memory, {}, {});
  vtr::start_detached(camera(card));
  while (card.poll()) { // brings each answer of the card to the coroutine that waits for it
  }

  std::ofstream image("camera.img", std::ios::binary);
  image.write(reinterpret_cast<const char*>(memory.data()), std::ssize(memory));
}
