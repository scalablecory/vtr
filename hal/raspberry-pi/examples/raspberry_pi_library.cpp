// A Raspberry Pi 3B with a keyboard and a network cable tells a library's readers where a book
// stands. Here the Pi, the keyboard and the network are models.
#include "library_bench.hpp"
#include "library_desk.hpp"

#include <cstdarg>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/network_socket.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/sockets.hpp>

namespace {

namespace pi = vtr::raspberry_pi;
using vtr::time::seconds;

void print(const char* format, ...) {
  va_list values;
  va_start(values, format);
  std::vprintf(format, values);
  va_end(values);
}

} // namespace

int main() {
  library_bench on;
  on.type(seconds(10), "12\n");
  on.type(seconds(11), "13\n");
  on.network.network.w.after(seconds(12), [&] { on.chip.set_cable(false); });
  on.network.network.w.after(seconds(15), [&] { on.chip.set_cable(true); });
  on.type(seconds(30), "451\n");
  on.type(seconds(31), "\n");

  decltype(on.pi)::board_type board(pi::pi3, on.time, on.pi.board());
  pi::usb_port usb(board);
  vtr::paged_buffer_pool<> buffers{2048};
  vtr::paged_buffer_pool<> streams{vtr::net::default_tcp_buffer};
  pi::network_socket network(usb, board, on.time, buffers);
  vtr::usb::keyboards keys(usb, on.time, buffers);
  vtr::usb::sockets sockets(usb, on.time, buffers, network, keys);
  vtr::net::protocol_stack<> machine({.secret = {1, 2}}, {},
                                     vtr::time::clock_ref(on.network.network.clock), buffers,
                                     {streams, streams});
  try {
    usb.start();
    network.start(); // asks the firmware for the Pi's own address
  } catch (const vtr::failure& e) {
    std::printf("the Pi: %s\n", e.what());
    return 1;
  }
  vtr::exec::on_line usb_line(on.interrupts, 0, usb);
  on.run(run_desk(sockets, network, keys, machine, on.time, buffers, {3, 4}, on.server, print),
         usb_line, machine);
  usb.shutdown();
}
