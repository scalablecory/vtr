// Target program (decision 0246, proposed): it is not built, and the component `raspberry-pi`
// does not exist yet.
//
// The diary of libraries/platform/usb/examples/usb_target.hpp on a Raspberry Pi 3B, whose four
// sockets are on a hub behind the one port of a DWC2 controller. A start-up of your own calls it,
// with the chip's registers mapped as device memory, the caches on and the counter set up.
#include "usb_target.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exec/serve.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>

namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

// The start-up has bound the interrupt pi::usb_interrupt to line 0 of `interrupts`.
void keep_diary(auto& time, auto& idle, auto& interrupts) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  static pi::usb_port usb(board);
  try {
    usb.start(); // the firmware switches it on
  } catch (const vtr::failure& e) {
    hw::print("USB: %s\n", e.what());
    return;
  }
  static diary book(usb, time, &hw::print);
  vtr::io::cancel_source stop; // nobody asks: it runs until the power goes
  vtr::exec::run(
      time,
      vtr::exec::when_any(stop, vtr::exec::serve(interrupts, 0, usb, stop.token()), book.run(stop)),
      idle, interrupts, usb);
}
