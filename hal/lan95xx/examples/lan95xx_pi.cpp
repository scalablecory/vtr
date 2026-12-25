// Wakes a PC from a Raspberry Pi 3B without an operating system. A start-up of your own calls it
// once, with the memory from 0x3f00'0000 on mapped as device memory and the caches on.
#include "wake.hpp"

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

template <class Host>
vtr::task<void> morning(network_socket<Host>& socket, vtr::buffer_pool& buffers,
                        vtr::exec::executor& time, vtr::io::mac_address who, bool& awake) {
  awake = co_await wake(socket, buffers, time, who);
}

// The start-up has bound pi::usb_interrupt to line 0 of `interrupts`.
bool wake_from_pi(vtr::exec::executor& time, hw::idle_source& idle, interrupt_source& interrupts,
                  vtr::io::mac_address who) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  static pi::usb_port usb(board);
  try {
    usb.start(); // the firmware switches it on
  } catch (const vtr::failure& e) {
    hw::print("USB: %s\n", e.what());
    return false;
  }
  const auto own = board.firmware().mac_address();
  if (!own) {
    hw::print("the Pi's own address: %s\n", describe(own.error()));
    return false;
  }
  static vtr::paged_buffer_pool<> buffers{2048};
  static network_socket socket(usb, time, buffers);
  socket.card.use_address({*own});

  vtr::exec::on_line usb_line(interrupts, 0, usb);
  bool awake = false;
  vtr::exec::run(time, morning(socket, buffers, time, who, awake), idle, interrupts, usb_line);
  return awake;
}
// guide: end
