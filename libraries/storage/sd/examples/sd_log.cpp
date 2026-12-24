// A weather station writes a line to its card every hour, into a file that a PC can open. Its
// owner takes the card out when he likes, and puts it back, or another one.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <expected>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/block/slice.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/partition.hpp>
#include <vtr/sd/legacy.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>

namespace fat = vtr::fat;
namespace sd = vtr::sd;
using slot_type = sd::testing::sim_host; // on a board, a driver from hal/
using card_type = sd::legacy::card<slot_type, vtr::exec::executor>;

// guide: add
using part_type = vtr::block::slice<card_type>;

// Looks for the card that is in the slot now. Returns its first partition, which is where a
// shop's card has its file system, or the whole card when it has no partitions.
vtr::task<part_type> find_card(card_type& card) {
  (co_await card.init({})).value();
  std::vector<std::byte> memory(512);
  vtr::lease buffer = vtr::lease::borrow(memory);
  const auto table = (co_await vtr::partition::read_table(card, buffer)).value();
  if (table.count == 0)
    co_return part_type(card, 0, card.geometry().block_count);
  co_return part_type(card, table.parts[0].first, table.parts[0].count);
}

vtr::task<std::expected<void, fat::error>> append(fat::volume<part_type>& volume,
                                                  std::string& line) {
  auto file = co_await volume.open("/weather.csv", {.create = true});
  if (!file)
    co_return std::unexpected(file.error());
  vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(line)));
  bytes.commit(static_cast<std::uint32_t>(line.size()));
  const auto written = co_await volume.write(*file, file->size, std::move(bytes));
  if (!written.first)
    co_return std::unexpected(written.first.error());
  co_return std::expected<void, fat::error>{};
}

// Adds a line to /weather.csv on that card. All is written before the end, and nothing is
// remembered, so between two calls the card may be taken out. Throws
// std::bad_expected_access when it did not work.
vtr::task<void> add_line(card_type& card, std::string line) {
  part_type part = co_await find_card(card);
  std::vector<std::byte> sectors(8 * 512);
  fat::volume<part_type> volume;
  (co_await volume.mount(part, sectors)).value();
  if (volume.needs_repair()) { // a write was broken off, ours or another's
    std::vector<std::uint64_t> bitmap(fat::repair_bitmap_words(volume.geometry()));
    fat::repair_report done;
    (co_await fat::repair(volume, bitmap, &done)).value();
    std::printf("repaired the card, %u files lost their end\n", done.tails);
  }
  const auto written = co_await append(volume, line);
  const auto closed = co_await volume.unmount(); // always, or a good card stays marked
  written.value();
  closed.value();
}
// guide: end

// guide: hour
vtr::task<void> hour(card_type& card, std::string line) {
  try {
    co_await add_line(card, line + "\n");
    std::printf("%s written\n", line.c_str());
  } catch (const std::bad_expected_access<vtr::errc>& e) {
    std::printf("%s lost, no use of a card: %s\n", line.c_str(), vtr::errc_name(e.error()));
  } catch (const std::bad_expected_access<fat::error>& e) {
    std::printf("%s lost, %s\n", line.c_str(),
                e.error() == fat::error::not_fat ? "the card has no FAT file system"
                                                 : "the card fails, or is full");
  } catch (const std::bad_expected_access<vtr::partition::error>& e) {
    std::printf("%s lost, %s\n", line.c_str(), vtr::partition::describe(e.error()));
  } catch (const std::exception& e) { // no memory
    std::printf("%s lost: %s\n", line.c_str(), e.what());
  }
}
// guide: end

// --- the bench: two cards and somebody who changes them ---

vtr::task<void> format(card_type& card) {
  std::vector<std::byte> sectors(8 * 512);
  part_type part = co_await find_card(card);
  (co_await fat::format(part, sectors)).value();
}

vtr::task<void> show(card_type& card) {
  std::vector<std::byte> sectors(8 * 512), memory(4096);
  fat::volume<part_type> volume;
  part_type part = co_await find_card(card);
  (co_await volume.mount(part, sectors, {.read_only = true})).value();
  fat::file file = (co_await volume.open("/weather.csv", {.write = false})).value();
  auto read = co_await volume.read(file, 0, vtr::lease::borrow(memory));
  read.first.value();
  const auto text = read.second.bytes();
  std::printf("%.*s", static_cast<int>(text.size()), reinterpret_cast<const char*>(text.data()));
}

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  constexpr std::uint32_t blocks = 8192;
  sd::testing::sim_card in_slot({.blocks = blocks});
  slot_type slot(in_slot);
  card_type card(slot, loop);
  const auto run = [&](vtr::task<void> work) {
    vtr::exec::run(loop, std::move(work), world, slot);
  };

  // Puts the card with these blocks and this number into the slot; returns what was there.
  const auto put_in = [&](std::vector<std::byte> content, std::uint32_t number) {
    std::vector<std::byte> before;
    for (std::uint32_t i = 0; i < blocks; ++i) {
      const auto block = in_slot.block(i);
      before.insert(before.end(), block.begin(), block.end());
      std::ranges::copy(std::span(content).subspan(std::size_t{i} * 512, 512), block.begin());
    }
    in_slot.o_.serial = number;
    in_slot.removed = false;
    in_slot.power_cycle();
    return before;
  };

  const vtr::partition::mbr_entry all{.type = 0x0c, .first = 2048, .count = blocks - 2048};
  vtr::partition::build_mbr(in_slot.block(0), {&all, 1}, /*disk_signature=*/1);
  run(format(card));
  run(hour(card, "8:00,5"));
  run(hour(card, "9:00,6"));
  in_slot.removed = true;
  run(hour(card, "10:00,6"));
  const auto first = put_in(std::vector<std::byte>(std::size_t{blocks} * 512), 2); // a blank one
  run(hour(card, "11:00,7"));
  put_in(first, 1);
  run(hour(card, "12:00,8"));
  std::puts("-- weather.csv");
  run(show(card));
}
