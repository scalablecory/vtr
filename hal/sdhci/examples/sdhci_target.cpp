// Target program (decision 0246, proposed): it is not built, and the component `raspberry-pi`
// does not exist yet.
//
// A Raspberry Pi 3 beside a door writes a line to the card in its slot each time somebody rings.
// A start-up of your own calls it, with the chip's registers mapped as device memory, the caches
// on and the counter set up.
#include <string>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp> // decision 0245
#include <vtr/gpio/button.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>
#include <vtr/sd/card.hpp>

namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

vtr::task<void> watch_door(auto& bell, auto& slot, auto& time, vtr::io::cancel_token stop) {
  vtr::sd::card card(slot, time);
  vtr::fat::drive drive(card, {.ours = "/door.txt"});
  for (unsigned n = 1; co_await bell.pressed(stop); ++n) {
    try {
      co_await drive.append("/door.txt", "ring " + std::to_string(n) + "\n");
    } catch (const vtr::failure& e) { // the card is out, full or broken: the next ring tries again
      hw::print("ring %u is not on the card: %s\n", n, e.what());
    }
  }
}

// The start-up has bound the interrupt pi::card_interrupt to line 0 of `interrupts`.
void keep_door_log(auto& bell, auto& time, auto& idle, auto& interrupts) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  static pi::card_slot slot(board); // its pins, its clock, and the wait that this chip needs
  try {
    slot.start();
  } catch (const vtr::failure& e) {
    hw::print("the card slot: %s\n", e.what());
    return;
  }
  vtr::io::cancel_source stop; // nobody asks: it runs until the power goes
  vtr::exec::on_line slot_line(interrupts, 0, slot);
  vtr::exec::run(time, watch_door(bell, slot, time, stop.token()), idle, interrupts, slot_line);
}
// With the card out, and somebody at the door:
// ring 1 is not on the card: no card answers: is one in, and is it an SD card?
