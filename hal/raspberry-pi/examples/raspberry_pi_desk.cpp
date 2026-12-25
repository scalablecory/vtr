// The same on a real Raspberry Pi, or QEMU's, without an operating system. A start-up of your own
// calls it once, with the memory from 0x3f00'0000 on mapped as device memory, and the caches on.
#include "desk.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>

// guide: pi
namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

struct board_lines { // your start-up's: opens a line that its interrupt handler shut
  static void open(unsigned line) noexcept;
};
using interrupt_source = vtr::exec::basic_interrupt_source<board_lines>;

// The start-up has bound pi::usb_interrupt to line 0 of `interrupts`, and pi::card_interrupt to
// line 1.
bool pi_at_desk(vtr::exec::executor& time, hw::idle_source& idle, interrupt_source& interrupts) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  static pi::card_slot slot(board); // its pins, its clock, and the wait that this chip needs
  static pi::usb_port usb(board);
  static vtr::paged_buffer_pool<> buffers{2048};
  try {
    slot.start();
    usb.start(); // the firmware switches it on
  } catch (const vtr::failure& e) {
    hw::print("the Pi: %s\n", e.what());
    return false;
  }
  vtr::exec::on_line usb_line(interrupts, 0, usb);
  vtr::exec::on_line slot_line(interrupts, 1, slot);
  vtr::exec::run(time, sit_at_desk(slot, usb, time, buffers, &hw::print), idle, interrupts,
                 usb_line, slot_line);
  return true;
}
// guide: end
