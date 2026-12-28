// Asks a memory card who made it, how large and how fast it is, and whether it was ever used.
// It only reads.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/block/read_write.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/error.hpp>
#include <vtr/sd/card.hpp>

namespace card_facts {

// `card`: an sd::card or an sd::high_speed_card. `print` takes what printf takes.
template <class Card, class Print>
vtr::task<void> show(Card& card, Print print) {
  if (const auto found = co_await card.init({}); !found) {
    print("no use of a card here: %s\n", vtr::errc_name(found.error()));
    co_return;
  }
  const vtr::sd::card_info& info = card.info();
  const vtr::sd::cid_info name = vtr::sd::parse_cid(info.cid); // what its maker wrote in it
  print("card %s, maker %02x, number %08x\n", name.product, name.manufacturer, name.serial);
  print("%u MB, %u MB a second at most\n", static_cast<unsigned>(info.blocks * 512 / 1'000'000),
        info.clock_hz / 8 * info.bus_width / 1'000'000);

  std::array<std::byte, 512> first;
  try {
    co_await vtr::block::read(card, 0, first); // block 0; as many as `first` holds
    const bool marked = first[510] == std::byte{0x55} && first[511] == std::byte{0xaa};
    print("%s\n", marked ? "it has a partition table or a file system"
                         : "block 0 has no mark: it is new, or damaged");
  } catch (const vtr::failure& e) {
    print("it cannot be read: %s\n", e.what());
  }
}

} // namespace card_facts
