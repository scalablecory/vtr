// Types on two simulated keyboards behind a hub, one of which is pulled out and put back.
#include "usb_typing.hpp"

#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

namespace usb = vtr::usb;
using vtr::time::milliseconds;

int main() {
  // guide: bench
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  static usb::testing::sim_host port;
  static vtr::paged_buffer_pool<> buffers{2048};

  usb::testing::keyboard_model big, small;
  usb::testing::hub_model hub(4);
  hub.plug(1, &big);
  hub.plug(2, &small);
  port.attach(&hub);
  world.after(milliseconds(1000), [&] {
    big.press(0x02, {0x0b}); // shift and H
    big.type(0x0c);          // I
  });
  world.after(milliseconds(1500), [&] { hub.unplug(1); });
  world.after(milliseconds(2000), [&] { small.type(0x1e); }); // 1
  world.after(milliseconds(2500), [&] { hub.plug(1, &big); });
  world.after(milliseconds(4000), [&] { big.type(0x1f); }); // 2
  // guide: end

  vtr::io::cancel_source stop;
  world.after(milliseconds(5000), [&] { stop.request_cancel(); });
  const auto show = [](char typed) { std::printf("%c\n", typed); };
  vtr::exec::run(time, typing(port, time, buffers, show, stop.token()), world, port);
  port.shutdown();
}
