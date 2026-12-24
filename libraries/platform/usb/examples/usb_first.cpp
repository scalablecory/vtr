// Says what is plugged into a simulated USB port.
#include "usb_meet.hpp"

#include <array>
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

namespace usb = vtr::usb;

vtr::task<void> show(auto& host, vtr::exec::executor& time) {
  alignas(64) static std::array<std::byte, 4096> memory;
  static usb::device device;
  vtr::lease scratch = vtr::lease::borrow(memory);
  if (const auto met = co_await meet(host, time, device, scratch, {}); !met) {
    std::puts(met.error() == vtr::io::error::not_connected ? "nothing is plugged in"
                                                           : "it does not answer as it should");
    co_return;
  }
  const char* kind = usb::hid::find_keyboard(scratch.bytes())  ? "a keyboard"
                     : usb::msc::find_storage(scratch.bytes()) ? "a stick or a disk"
                                                               : "something else";
  std::printf("%04x:%04x is %s\n", device.descriptor.vendor, device.descriptor.product, kind);
}

int main() {
  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  usb::testing::sim_host port;
  usb::testing::keyboard_model keyboard;

  vtr::exec::run(executor, show(port, executor), world, port);
  port.attach(&keyboard);
  vtr::exec::run(executor, show(port, executor), world, port);
}
