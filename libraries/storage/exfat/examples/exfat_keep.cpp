// A card that fails while it saves, and a program that gets its notes onto it all the same.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>

namespace exfat = vtr::exfat;
using card_type = vtr::block::legacy::memory_device<>;
using volume_type = exfat::volume<card_type>;

struct storage {
  card_type& card;
  std::vector<std::byte> sectors = std::vector<std::byte>(8 * 512);
  std::vector<std::uint32_t> letters = std::vector<std::uint32_t>(exfat::upcase_room);
  volume_type volume = {};
  int mounted_again = 0;
};

vtr::task<void> write(volume_type& volume, const std::string& note) {
  auto file = (co_await volume.open("/note.txt", {.create = true, .truncate = true})).value();
  std::string copy = note;
  vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(copy)));
  bytes.commit(static_cast<std::uint32_t>(copy.size()));
  (co_await volume.write(file, 0, std::move(bytes))).first.value();
}

// guide: safe
// Makes a note safe that was written. `note` is all that was written since the last good sync.
// False: this card does not save any more.
vtr::task<bool> make_safe(storage& on, const std::string& note) {
  for (int tries = 0; tries < 5; ++tries) {
    const auto saved = co_await on.volume.sync();
    if (saved)
      co_return true;
    if (saved.error() != exfat::error::writes_lost)
      continue; // the volume has everything yet, and the next sync writes it again

    on.volume.abandon(); // it does not have the note any more, but we do
    (co_await on.volume.mount(on.card, on.sectors, on.letters)).value();
    std::vector<std::uint64_t> bitmap(exfat::repair_bitmap_words(on.volume.geometry()));
    (co_await exfat::repair(on.volume, bitmap)).value();
    co_await write(on.volume, note);
    ++on.mounted_again;
  }
  co_return false;
}
// guide: end

vtr::task<void> save(storage& on, std::string note, bool& safe) {
  (co_await exfat::format(on.card, on.sectors)).value();
  (co_await on.volume.mount(on.card, on.sectors, on.letters)).value();
  co_await write(on.volume, note);
  on.card.fail_next(1); // the first request of the sync
  safe = co_await make_safe(on, note);
}

vtr::task<void> look(storage& on, std::string note, bool& there) {
  (co_await on.volume.mount(on.card, on.sectors, on.letters, {.read_only = true})).value();
  auto file = (co_await on.volume.open("/note.txt", {.write = false})).value();
  std::string text(note.size(), ' ');
  const auto bytes = std::as_writable_bytes(std::span(text));
  const auto got = (co_await on.volume.read(file, 0, vtr::lease::borrow(bytes))).first;
  there = file.size == note.size() && got.value() == note.size() && text == note;
}

void run(card_type& card, vtr::task<void> work) {
  vtr::start_detached(std::move(work));
  while (card.poll()) {
  }
}

int main() {
  for (const std::size_t size : {100, 4096}) {
    const std::string note(size, 'x');
    int again = 0, missing = 0;
    for (unsigned seed = 0; seed < 100; ++seed) { // which writes the card loses when it fails
      std::vector<std::byte> memory(1 << 20), cache(1 << 20), log(65536);
      card_type card({.seed = seed}, memory, cache, log);
      storage on{.card = card};
      bool safe = false, there = false;
      run(card, save(on, note, safe));
      again += on.mounted_again;
      card.power_cut(vtr::block::lose_every_unflushed_write);
      card.power_on();
      storage after{.card = card};
      run(card, look(after, note, there));
      missing += !safe || !there;
    }
    std::printf("100 notes of %4zu bytes: mounted again for %3d, missing after a power cut %d\n",
                size, again, missing);
  }
}
