// Types on a simulated keyboard, pulls it out, puts it back, and plugs a stick in instead.
#include "usb_typing.hpp"

#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>
#include <vtr/usb/testing/sim_storage.hpp>

namespace usb = vtr::usb;
using vtr::time::milliseconds;

const char* say(vtr::io::error why) {
  switch (why) {
  case vtr::io::error::not_connected:
    return "nothing is plugged in";
  case vtr::io::error::unsupported:
    return "that is no keyboard";
  case vtr::io::error::canceled:
    return "stopped";
  default:
    return "it does not answer as it should";
  }
}

// guide: again
template <class Host>
vtr::task<void> keep_typing(Host& host, vtr::exec::executor& time, keyboard_port<Host>& on,
                            vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    const auto why = co_await typing(host, time, on, [](char c) { std::printf("%c\n", c); }, stop);
    std::puts(say(why));
    co_await time.sleep_for(milliseconds(1000), stop); // and look again
  }
}
// guide: end

int main() {
  // guide: bench
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  static usb::testing::sim_host port;
  static keyboard_port<usb::testing::sim_host> on;

  usb::testing::keyboard_model keyboard;
  usb::testing::storage_model stick;
  port.attach(&keyboard);
  world.after(milliseconds(500), [&] {
    keyboard.press(0x02, {0x0b}); // shift and H
    keyboard.type(0x0c);          // I
  });
  world.after(milliseconds(1000), [&] { port.detach(); });
  world.after(milliseconds(2500), [&] { port.attach(&keyboard); });
  world.after(milliseconds(3000), [&] { keyboard.type(0x1e); }); // 1
  world.after(milliseconds(3500), [&] { port.attach(&stick); });
  // guide: end

  vtr::io::cancel_source stop;
  world.after(milliseconds(5000), [&] { stop.request_cancel(); });
  vtr::exec::run(executor, keep_typing(port, executor, on, stop.token()), world, port);
  port.shutdown();
}
