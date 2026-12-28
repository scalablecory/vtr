// Wakes a PC from a Raspberry Pi 3B: the whole program for a board. lan95xx_pi.cpp runs it on a
// simulated Pi.
#pragma once

#include "wake.hpp"

#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/network_socket.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>

// guide: pi
namespace pi = vtr::raspberry_pi;

vtr::task<void> morning(auto& computer, auto& network, vtr::buffer_pool& buffers,
                        vtr::io::mac_address who, bool& awake) {
  awake = co_await wake(network, buffers, computer.time(), who);
}

// `computer` is the program's pi::computer. Throws vtr::failure when the network cannot start.
bool wake_from_pi(auto& computer, vtr::io::mac_address who) {
  static pi::usb_port usb(computer);
  static vtr::paged_buffer_pool<> buffers{2048};
  static pi::network_socket network(usb, computer, computer.time(), buffers);
  usb.start();     // the firmware switches it on
  network.start(); // and knows the Pi's own address
  bool awake = false;
  computer.run(with_network(usb, network, computer.time(), buffers,
                            morning(computer, network, buffers, who, awake)));
  usb.shutdown(); // or it goes on writing into the buffers
  return awake;
}
// guide: end
