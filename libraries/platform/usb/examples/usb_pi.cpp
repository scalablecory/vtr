// The board's side of usb_typing.hpp: keyboards on a Raspberry Pi 3 or Zero 2 W without an
// operating system. A start-up of your own calls it once, with the memory from 0x3f00'0000 on
// mapped as device memory and the caches on.
#include "usb_typing.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>

// guide: board
namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

struct board_lines { // your start-up's: opens a line that its interrupt handler shut
  static void open(unsigned line) noexcept;
};
using interrupt_source = vtr::exec::basic_interrupt_source<board_lines>;

// The start-up has bound pi::usb_interrupt to line 0 of `interrupts`. False: USB did not start.
bool typing_on_pi(vtr::exec::executor& time, hw::idle_source& idle, interrupt_source& interrupts,
                  void (*put)(char), vtr::io::cancel_token stop) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  static pi::usb_port usb(board); // the controller writes into it
  static vtr::paged_buffer_pool<> buffers{2048};
  try {
    usb.start(); // the firmware switches it on
  } catch (const vtr::failure& e) {
    hw::print("USB: %s\n", e.what());
    return false;
  }
  vtr::exec::on_line usb_line(interrupts, 0, usb);
  vtr::exec::run(time, typing(usb, time, buffers, put, stop), idle, interrupts, usb_line);
  usb.shutdown();
  return true;
}
// guide: end
