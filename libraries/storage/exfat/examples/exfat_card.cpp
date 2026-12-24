// What a card that somebody puts in turns out to be. The program mounts the exFAT file system of
// each, or says why it does not, and formats none of them.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/block/slice.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/partition.hpp>

namespace exfat = vtr::exfat;
namespace partition = vtr::partition;
using card_type = vtr::block::legacy::memory_device<>;

// guide: words
const char* in_words(exfat::error code) {
  switch (code) {
  case exfat::error::io:
    return "the card does not answer: it is out, or worn out";
  case exfat::error::not_exfat:
    return "the card has no exFAT file system, or a broken one";
  case exfat::error::needs_repair:
    return "the card was pulled out too early, and needs a repair";
  case exfat::error::corrupt:
    return "what is on the card makes no sense";
  case exfat::error::no_space:
    return "the card is full";
  case exfat::error::read_only:
    return "the file or the card is marked read-only, or was opened so";
  case exfat::error::not_found:
    return "there is no such file, or no such directory";
  case exfat::error::invalid_name:
    return "a file cannot have that name";
  default:
    return "that cannot be done";
  }
}
// guide: end

// guide: find
using part_type = vtr::block::slice<card_type>;
using volume_type = exfat::volume<part_type>;

struct storage {
  card_type& card;
  std::span<std::byte> sectors;     // eight blocks of memory, aligned as the card wants it
  std::span<std::uint32_t> letters; // exfat::upcase_room of them
  std::optional<part_type> part;    // where the file system is
  volume_type volume;
};

vtr::task<exfat::result<void>> mount_part(storage& on, std::uint64_t first, std::uint64_t count) {
  on.part.emplace(on.card, first, count);
  co_return co_await on.volume.mount(*on.part, on.sectors, on.letters);
}

// Mounts the first exFAT file system of the card, which may be one as a whole or have
// partitions. not_exfat: it has none.
vtr::task<exfat::result<void>> mount_first(storage& on) {
  const vtr::io::block_geometry shape = on.card.geometry();
  vtr::lease block = vtr::lease::borrow(on.sectors.first(shape.block_size));
  const auto table = co_await partition::read_table(on.card, block);
  if (!table && table.error() == partition::error::io)
    co_return std::unexpected(exfat::error::io);
  if (!table)
    co_return std::unexpected(exfat::error::not_exfat);
  if (table->k == partition::kind::none)
    co_return co_await mount_part(on, 0, shape.block_count);
  for (const partition::partition_info& part : table->partitions()) {
    const auto mounted = co_await mount_part(on, part.first, part.count);
    if (mounted || mounted.error() != exfat::error::not_exfat)
      co_return mounted;
  }
  co_return std::unexpected(exfat::error::not_exfat);
}
// guide: end

// Whether the whole card is a FAT file system.
vtr::task<bool> is_fat(card_type& card, std::span<std::byte> sectors) {
  vtr::fat::volume<card_type> volume;
  const auto mounted = co_await volume.mount(card, sectors, {.read_only = true});
  if (mounted)
    (void)co_await volume.unmount();
  co_return mounted.has_value();
}

vtr::task<void> put_in(const char* what, card_type& card) {
  std::vector<std::byte> sectors(8 * 512);
  std::vector<std::uint32_t> letters(exfat::upcase_room);
  storage on{.card = card, .sectors = sectors, .letters = letters, .part = {}, .volume = {}};
  const auto found = co_await mount_first(on);
  std::string answer;
  if (!found) {
    const bool fat = co_await is_fat(card, sectors);
    answer = fat ? "it is a FAT card: use vtr::fat" : in_words(found.error());
  } else if (on.volume.needs_repair()) {
    answer = in_words(exfat::error::needs_repair);
  } else {
    answer = "\"" + std::string(on.volume.label()) + "\" is ready";
  }
  if (found)
    (void)co_await on.volume.unmount();
  std::printf("%-26s %s\n", what, answer.c_str());
}

struct test_card {
  std::vector<std::byte> memory = std::vector<std::byte>(4 << 20);
  std::vector<std::byte> scratch = std::vector<std::byte>(8 * 512);
  card_type card{{.volatile_cache = false}, memory, {}, {}};
};

void run(card_type& card, vtr::task<void> work) {
  vtr::start_detached(std::move(work));
  while (card.poll()) {
  }
}

vtr::task<void> make_exfat(test_card& on, std::uint64_t first) {
  part_type part(on.card, first, on.card.geometry().block_count - first);
  (co_await exfat::format(part, on.scratch, {.label = "HOLIDAY"})).value();
}

vtr::task<void> make_fat(test_card& on) {
  (co_await vtr::fat::format(on.card, on.scratch, {.label = "HOLIDAY"})).value();
}

// As a program that stops without unmount leaves it.
vtr::task<void> use_and_stop(test_card& on) {
  std::vector<std::uint32_t> letters(exfat::upcase_room);
  exfat::volume<card_type> volume;
  (co_await volume.mount(on.card, on.scratch, letters)).value();
}

int main() {
  test_card whole;
  run(whole.card, make_exfat(whole, 0));
  run(whole.card, put_in("exFAT on the whole card:", whole.card));

  test_card shop; // as cards are sold: one partition, from 1 MiB on
  const partition::mbr_entry entry{.type = 0x07, .first = 2048, .count = 8192 - 2048};
  partition::build_mbr(std::span(shop.memory).first(512), std::span(&entry, 1), 1);
  run(shop.card, make_exfat(shop, 2048));
  run(shop.card, put_in("exFAT in a partition:", shop.card));

  run(whole.card, use_and_stop(whole));
  run(whole.card, put_in("pulled out in use:", whole.card));

  run(whole.card, make_fat(whole));
  run(whole.card, put_in("formatted with FAT since:", whole.card));

  test_card blank;
  run(blank.card, put_in("never formatted:", blank.card));

  shop.card.fail_reads(2048, 1);
  run(shop.card, put_in("with a sector that broke:", shop.card));
}
