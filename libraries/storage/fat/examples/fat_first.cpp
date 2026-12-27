// A weather station's log on a memory card. The card is a piece of memory here, which the
// program saves as card.img at the end: a PC opens that file as it would the card.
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
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>

namespace fat = vtr::fat;

using card_type = vtr::block::legacy::memory_device<>;
using volume_type = fat::volume<card_type>;

// Adds a line at the end of a file.
vtr::task<void> add(volume_type& volume, fat::file& file, std::string line) {
  vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(line)));
  bytes.commit(static_cast<std::uint32_t>(line.size()));
  (co_await volume.write(file, file.size, std::move(bytes))).first.value();
}

vtr::task<void> keep_log(card_type& card) {
  std::vector<std::byte> sectors(8 * 512); // the volume keeps the sectors it works on here
  volume_type volume;
  try {
    (co_await fat::format(card, sectors, {.label = "WEATHER"})).value(); // erases the card
    (co_await volume.mount(card, sectors)).value();

    (co_await volume.mkdir("/2026")).value();
    fat::file log =
        (co_await volume.open("/2026/December, kitchen window.csv", {.create = true})).value();
    co_await add(volume, log, "day,celsius\n");
    for (int day = 1; day <= 24; ++day)
      co_await add(volume, log, std::to_string(day) + "," + std::to_string(7 - day / 3) + "\n");

    const fat::file directory = (co_await volume.open("/2026")).value();
    fat::dir_cursor place = volume.list(directory);
    while (const auto entry = co_await volume.next(place))
      std::printf("%5u bytes  %s\n", entry->size, std::string(entry->name_view()).c_str());

    (co_await volume.unmount()).value(); // writes what is left: now the card may be taken out
  } catch (const std::bad_expected_access<fat::error>& failed) {
    std::printf("the card failed: error %d\n", static_cast<int>(failed.error()));
  }
}

int main() {
  std::vector<std::byte> memory(4 << 20); // a card of 4 MiB
  card_type card({.volatile_cache = false}, memory, {}, {});
  vtr::start_detached(keep_log(card));
  while (card.poll()) { // brings each answer of the card to the coroutine that waits for it
  }

  // The file gets its name when it is whole, so a full disk leaves no half card.
  std::ofstream image("card.img.part", std::ios::binary);
  image.write(reinterpret_cast<const char*>(memory.data()), std::ssize(memory));
  image.close();
  std::error_code no;
  if (image)
    std::filesystem::rename("card.img.part", "card.img", no);
  if (!image || no) {
    std::remove("card.img.part");
    std::fputs("card.img cannot be written: is the disk full?\n", stderr);
    return 1;
  }
}
