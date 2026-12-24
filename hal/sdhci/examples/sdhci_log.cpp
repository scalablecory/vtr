// Adds a line to a file on an SD card, which a PC can read afterwards. The slot and the card are
// models, and `prepare` makes the card what a shop sells: one FAT partition, nothing in it.
#include "slot_bench.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <span>
#include <string>
#include <vector>
#include <vtr/block/slice.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/partition.hpp>
#include <vtr/sd/legacy.hpp>

namespace {

// guide: log
namespace fat = vtr::fat;
using card_type = vtr::sd::legacy::card<bench::driver, vtr::exec::executor>;
using part_type = vtr::block::slice<card_type>;

// Adds a line to the end of a file on the card's first partition, and makes the file if it is not
// there. When this returns, the line outlives a power cut. One call at a time. `sectors` is aligned
// to 4 bytes and has room for eight blocks. Whatever fails throws: the line may be there or not.
vtr::task<void> add_line(card_type& card, std::string path, std::string line,
                         std::span<std::byte> sectors) {
  vtr::lease block = vtr::lease::borrow(sectors);
  const auto table = (co_await vtr::partition::read_table(card, block)).value();
  part_type part(card, 0, card.geometry().block_count); // some cards have no partitions
  if (table.count != 0)
    part = part_type(card, table.partitions()[0].first, table.partitions()[0].count);

  fat::volume<part_type> volume;
  (co_await volume.mount(part, sectors)).value();
  if (volume.needs_repair()) { // the power went, or the card, before an earlier unmount
    std::vector<std::uint64_t> bitmap(fat::repair_bitmap_words(volume.geometry()));
    (co_await fat::repair(volume, bitmap)).value();
  }
  fat::file log = (co_await volume.open(path, {.create = true})).value();
  vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(line)));
  bytes.commit(bytes.tailroom()); // all of the line is to be written
  (co_await volume.write(log, log.size, std::move(bytes))).first.value();
  (co_await volume.unmount()).value();
  std::printf("%s has %u bytes now\n", path.c_str(), log.size);
}
// guide: end

vtr::task<void> prepare(card_type& card, std::span<std::byte> sectors) {
  part_type part(card, 2048, 126976);
  (co_await fat::format(part, sectors, {.label = "CARD"})).value();
}

// guide: door
// Each time the door opens.
vtr::task<void> door_opens(card_type& card, std::string when) {
  alignas(4) static std::array<std::byte, 8UL * 512> sectors;
  try {
    if (!card.converted().ready()) // not greeted yet, or exchanged
      (co_await card.converted().init({})).value();
    co_await add_line(card, "/door.txt", when + " open\n", sectors);
  } catch (const std::exception&) {
    std::printf("the line of %s may be missing\n", when.c_str());
  }
}
// guide: end

vtr::task<void> day(bench& on) {
  alignas(4) static std::array<std::byte, 8UL * 512> sectors;
  card_type card(on.host, on.loop);
  (co_await card.converted().init({})).value();
  co_await prepare(card, sectors);
  co_await door_opens(card, "08:15");
  on.slot.pull_card();
  co_await door_opens(card, "12:05");
  on.slot.put_card();
  co_await door_opens(card, "17:40");
}

} // namespace

int main() {
  slot_model slot;
  const vtr::partition::mbr_entry part{.type = 0x0c, .first = 2048, .count = 126976};
  vtr::partition::build_mbr(slot.card.block(0), {&part, 1}, 0x1234);
  bench on{.slot = slot};
  if (!on.start())
    return 1;
  on.run(day(on));
}
