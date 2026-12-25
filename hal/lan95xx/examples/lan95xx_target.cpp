// Target program (decision 0246, proposed): it is not built, and the component `raspberry-pi`
// does not exist yet.
//
// A Raspberry Pi 3B wakes a PC over its network socket when somebody presses the space bar of a
// keyboard in any of its USB sockets: the network chip is a device on the same hub. A start-up of
// your own calls it, with the chip's registers mapped as device memory, the caches on and the
// counter set up. The network and the keyboards at once are the record's last step, and come in a
// batch of their own.
#include <cstring>
#include <utility>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/address.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/network_socket.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/sockets.hpp>

namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

// The frame that wakes a PC: to everybody, six bytes of 0xff and sixteen times its own address.
// False: the frames before it are still waiting, and there is no room. True: it goes out. Whether
// the PC then wakes, nobody says.
[[nodiscard]] bool call(auto& network, vtr::buffer_pool& buffers, const vtr::io::mac_address& who) {
  namespace ethernet = vtr::ethernet;
  constexpr auto everybody = vtr::io::mac_address::broadcast();
  constexpr std::uint16_t wake_up = 0x0842;
  vtr::lease frame = buffers.try_acquire();
  if (frame.empty())
    return false;
  const auto bytes = frame.append(ethernet::header_size + 17 * 6);
  ethernet::write(bytes, {everybody, network.mac(), wake_up});
  std::byte* place = &bytes[ethernet::header_size];
  ethernet::store_mac(place, everybody);
  for (int i = 0; i < 16; ++i)
    ethernet::store_mac(place += 6, who);
  return network.try_transmit(std::move(frame)).has_value();
}

vtr::task<void> wake_on_space(auto& keys, auto& network, vtr::buffer_pool& buffers,
                              vtr::io::mac_address who, vtr::io::cancel_token stop) {
  while (const auto key = co_await keys.pressed(stop)) {
    if (key->ascii != ' ')
      continue;
    try {
      if (call(network, buffers, who))
        hw::print("called\n");
      else
        hw::print("not called: too many calls at once, press again\n");
    } catch (const vtr::failure& e) { // the chip is gone, or not up yet
      hw::print("not called: %s\n", e.what());
    }
  }
}

// The start-up has bound the interrupt pi::usb_interrupt to line 0 of `interrupts`.
void wake_from_pi(auto& time, auto& idle, auto& interrupts, vtr::io::mac_address who) {
  static vtr::paged_buffer_pool<> buffers{2048};
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  static pi::usb_port usb(board);
  static pi::network_socket network(usb, board, time, buffers);
  static vtr::usb::keyboards keys(usb, time, buffers);
  static vtr::usb::sockets sockets(usb, time, buffers, network, keys);
  try {
    usb.start();
    network.start(); // asks the firmware for the Pi's own address
  } catch (const vtr::failure& e) {
    hw::print("%s\n", e.what());
    return;
  }
  vtr::io::cancel_source stop;
  const auto until = stop.token();
  vtr::exec::on_line usb_line(interrupts, 0, usb);
  vtr::exec::run(time,
                 vtr::exec::when_any(stop, sockets.run(until), network.run(until),
                                     wake_on_space(keys, network, buffers, who, until)),
                 idle, interrupts, usb_line);
}
