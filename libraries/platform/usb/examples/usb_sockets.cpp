// A hub with a keyboard and a stick on the simulated port, and the stick is pulled out.
#include "usb_sockets.hpp"

#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>
#include <vtr/usb/testing/sim_storage.hpp>

namespace usb = vtr::usb;
using vtr::time::milliseconds;

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  static usb::testing::sim_host port;
  static everything<usb::testing::sim_host> all(port, executor);

  // guide: bench
  usb::testing::hub_model hub(4);
  usb::testing::keyboard_model keyboard;
  usb::testing::storage_model stick({.blocks = 65536});
  hub.plug(1, &keyboard);
  hub.plug(3, &stick);
  port.attach(&hub);
  vtr::io::cancel_source stop;
  world.after(milliseconds(5000), [&] { hub.unplug(3); });
  world.after(milliseconds(8000), [&] { stop.request_cancel(); });
  vtr::exec::run(executor, all.run(executor, stop), world, port);
  // guide: end
  port.shutdown();
}
