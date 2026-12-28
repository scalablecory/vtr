// A Raspberry Pi's own devices that start in one call, compiled for each freestanding target, as
// device_probe.cpp compiles those of a PCI bus.
#include "device_probe.hpp"

#include <array>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>
#include <vtr/raspberry_pi/network_socket.hpp>
#include <vtr/raspberry_pi/serial_port.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/sockets.hpp>

namespace {

namespace pi = vtr::raspberry_pi;
using namespace device_probe;

template <class Slot>
vtr::task<void> meet_card(Slot& slot, vtr::exec::executor& time) {
  vtr::sd::card card(slot, time);
  (void)co_await card.init({});
}

template <class Port>
vtr::task<void> take_lines(Port& port) {
  std::array<char, 32> room;
  while (co_await port.read_line(room, {}))
    ;
  (void)co_await port.read_line(room);
}

template <class Port>
vtr::task<void> ask_a_scale(Port& port, vtr::exec::executor& time) {
  std::array<char, 32> room;
  if (co_await port.ask(time, "S\r\n", room, vtr::time::seconds(2)))
    co_await port.write(time, "thank you\r\n");
  (void)co_await port.write(time, "\r\n", {});
}

} // namespace

extern "C" bool vtr_freestanding_raspberry_pi(vtr::exec::executor& time, vtr::buffer_pool& buffers,
                                              vtr::exec::basic_interrupt_source<line_gate>& lines) {
  static pi::board<same_memory> board(pi::pi3, time);
  static pi::card_slot slot(board);
  static pi::usb_port usb(board);
  slot.start();
  usb.start();
  vtr::exec::on_line usb_line(lines, 0, usb);
  vtr::exec::on_line slot_line(lines, 1, slot);
  return usb_line.poll() && slot_line.poll() && time.spawn(first_key(usb, time, buffers)) &&
         time.spawn(meet_card(slot, time));
}

extern "C" bool vtr_freestanding_serial_port(vtr::exec::executor& time,
                                             vtr::exec::basic_interrupt_source<line_gate>& lines) {
  static pi::board<same_memory> board(pi::pi3, time);
  static pi::serial_port port(board, 115'200);
  port.start();
  vtr::exec::on_line line(lines, 2, port);
  return line.poll() && time.spawn(take_lines(port)) && time.spawn(ask_a_scale(port, time));
}

extern "C" bool vtr_freestanding_network_socket(vtr::exec::executor& time,
                                                vtr::buffer_pool& buffers) {
  static pi::board<same_memory> board(pi::pi3, time);
  static pi::usb_port usb(board);
  static pi::network_socket own(usb, board, time, buffers);
  static pi::network_socket adapter(usb, board, time, buffers, pi::ecm_adapter{});
  static vtr::usb::sockets sockets(usb, time, buffers, own, adapter);
  own.start();
  adapter.start();
  return time.spawn(sockets.run({})) && time.spawn(first_frame(own, time, buffers)) &&
         time.spawn(first_frame(adapter, time, buffers));
}
