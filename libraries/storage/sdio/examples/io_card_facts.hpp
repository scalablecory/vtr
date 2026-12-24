// Asks an SDIO card what it is: its maker, its line, and each of its functions.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/sdio/bus.hpp>

namespace io_card_facts {

// `print` takes what printf takes.
template <class Host, class Print>
vtr::task<void> show(vtr::sdio::bus<Host>& bus, Print print) {
  try {
    (void)co_await bus.start(); // could only say "canceled", and nobody can cancel here
    const vtr::sdio::card_info& card = bus.info();
    print("card %04x:%04x, %u lines at %u kHz\n", card.manufacturer, card.product, card.bus_width,
          static_cast<unsigned>(card.clock_hz / 1000));
    for (std::uint8_t number = 1; number <= vtr::sdio::max_function; ++number)
      if (const vtr::sdio::function_info& function = card.functions[number]; function.present)
        print("function %u: kind %u, blocks of up to %u bytes\n", number, function.interface,
              function.max_block_size);
    if (card.memory)
      print("and a memory card, which this library leaves alone\n");
  } catch (const vtr::failure& e) {
    print("no use of a card here: %s\n", e.what());
  }
}

} // namespace io_card_facts
