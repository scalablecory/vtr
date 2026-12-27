// A trail camera puts its clips on a memory card. A clip gets its name when all of it is on the
// card. The card is a piece of memory here, which the program saves as camera.img at the end: a
// PC should open that file as it would the card.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <system_error>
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

// Films something, and gives the clip its name when it is whole: "name (2)" if there is a clip of
// that name.
vtr::task<void> film(volume_type& volume, std::string name, int seconds) {
  exfat::file clip =
      (co_await volume.open("/Clips/unfinished", {.create = true, .truncate = true})).value();
  std::vector<std::byte> second(20'000, std::byte{0x5a}); // what the camera sees
  for (int i = 0; i < seconds; ++i)
    co_await add(volume, clip, second);
  auto named = co_await volume.rename("/Clips/unfinished", "/Clips/" + name + ".mov");
  for (int i = 2; !named && named.error() == exfat::error::exists; ++i)
    named = co_await volume.rename("/Clips/unfinished",
                                   "/Clips/" + name + " (" + std::to_string(i) + ").mov");
  named.value();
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
    co_await film(volume, "06.12 a fox at the feeder", 9);
    co_await film(volume, "07.40 Füchse, two of them", 31);
    co_await film(volume, "06.12 a fox at the feeder", 4); // the clock was set back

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

  // The file gets its name when it is whole, as a clip does, so a full disk leaves no half card.
  std::ofstream image("camera.img.part", std::ios::binary);
  image.write(reinterpret_cast<const char*>(memory.data()), std::ssize(memory));
  image.close();
  std::error_code no;
  if (image)
    std::filesystem::rename("camera.img.part", "camera.img", no);
  if (!image || no) {
    std::remove("camera.img.part");
    std::fputs("camera.img cannot be written: is the disk full?\n", stderr);
    return 1;
  }
}
