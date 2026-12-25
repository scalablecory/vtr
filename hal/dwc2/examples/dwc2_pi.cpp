// What is plugged into a Raspberry Pi 3B, without an operating system? A start-up of your own
// calls it once, with the memory from 0x3f00'0000 on mapped as device memory and the caches on.
#include "usb_list.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>

// guide: pi
namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

struct board_lines { // your start-up's: opens a line that its interrupt handler shut
  static void open(unsigned line) noexcept;
};
using interrupt_source = vtr::exec::basic_interrupt_source<board_lines>;

template <class Usb>
vtr::task<void> look(Usb& usb, vtr::exec::executor& time, bool& good) {
  static vtr::paged_buffer_pool<> memory{2048};
  vtr::usb::hub_device hub(usb, time, memory);
  vtr::usb::device board;
  const auto started = co_await start_hub(hub, board);
  if (!started) {
    hw::print("the board's hub: %s\n", text(started.error()));
    co_return;
  }
  good = co_await list_sockets(hub, &hw::print);
}

// The start-up has bound pi::usb_interrupt to line 0 of `interrupts`.
bool list_usb_of_pi(vtr::exec::executor& time, hw::idle_source& idle,
                    interrupt_source& interrupts) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  static pi::usb_port usb(board); // a vtr::dwc2::host, with what the Pi's needs
  try {
    usb.start(); // the firmware switches it on
  } catch (const vtr::failure& e) {
    hw::print("USB: %s\n", e.what());
    return false;
  }
  vtr::exec::on_line usb_line(interrupts, 0, usb);
  bool good = false;
  vtr::exec::run(time, look(usb, time, good), idle, interrupts, usb_line);
  return good;
}
// guide: end
