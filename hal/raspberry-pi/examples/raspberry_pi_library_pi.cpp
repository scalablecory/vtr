// The library's desk on a real Raspberry Pi 3B, or QEMU's, without an operating system. A start-up
// of your own calls it once, with the memory from 0x3f00'0000 on mapped as device memory, and the
// caches on.
#include "library_desk.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/network_socket.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/sockets.hpp>

// guide: library
namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

struct board_lines { // your start-up's: opens a line that its interrupt handler shut
  static void open(unsigned line) noexcept;
};
using interrupt_source = vtr::exec::basic_interrupt_source<board_lines>;

// QEMU's Pi has a USB network adapter in the place of the chip. A real Pi 3B: pi::own_chip.
using network_chip = pi::ecm_adapter;

// The start-up has bound pi::usb_interrupt to line 0 of `interrupts`. The two secrets come from the
// board's source of random numbers.
bool pi_in_library(vtr::time::clock_ref clock, vtr::exec::executor& time, hw::idle_source& idle,
                   interrupt_source& interrupts, vtr::random::key stack_secret,
                   vtr::random::key address_secret, vtr::io::ipv4_endpoint server) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  static pi::usb_port usb(board);
  static vtr::paged_buffer_pool<> buffers{2048};
  static vtr::paged_buffer_pool<> streams{net::default_tcp_buffer};
  static pi::network_socket network(usb, board, time, buffers, network_chip{});
  static vtr::usb::keyboards keys(usb, time, buffers);
  static vtr::usb::sockets sockets(usb, time, buffers, network, keys);
  static net::protocol_stack<> machine({.secret = stack_secret}, {.connections = 4}, clock, buffers,
                                       {streams, streams});
  try {
    usb.start();
    network.start(); // the Pi's own chip has its address from the firmware
  } catch (const vtr::failure& e) {
    hw::print("the Pi: %s\n", e.what());
    return false;
  }
  vtr::exec::on_line usb_line(interrupts, 0, usb);
  vtr::exec::run(
      time,
      run_desk(sockets, network, keys, machine, time, buffers, address_secret, server, &hw::print),
      idle, interrupts, usb_line, machine);
  usb.shutdown(); // or it goes on writing into the buffers
  return true;
}
// guide: end
