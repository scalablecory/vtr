// Barcode scanners on a simulated USB port: two that scan at once, and one that is pulled out in
// the middle of a number.
#include <array>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/any_scanner.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

namespace usb = vtr::usb;
using vtr::time::milliseconds;

// guide: scans
// Shows each number that is scanned, until `stop`.
vtr::task<void> show_scans(auto& scanner, vtr::io::cancel_token stop) {
  std::array<char, 48> room;
  while (const auto line = co_await scanner.read_line(room, stop)) {
    if (line->good())
      std::printf("%.*s\n", static_cast<int>(line->text().size()), line->text().data());
    else
      std::printf("Please scan again: %s.\n", describe(line->why()));
  }
  co_await scanner.close();
}
// guide: end

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  static usb::testing::sim_host port;

  usb::testing::keyboard_model door, desk;
  usb::testing::hub_model hub(4);
  hub.plug(1, &door);
  hub.plug(2, &desk);
  port.attach(&hub);
  const auto digits = [](usb::testing::keyboard_model& on, std::string_view number) {
    for (const char digit : number)
      on.type(static_cast<std::uint8_t>(digit == '0' ? 0x27 : 0x1e + (digit - '1')));
  };
  constexpr std::uint8_t enter = 0x28;
  world.after(milliseconds(3000), [&] {
    digits(door, "1234");
    digits(desk, "5678"); // at the same moment
    door.type(enter);
    desk.type(enter);
  });
  world.after(milliseconds(5000), [&] { digits(door, "99"); });
  world.after(milliseconds(5500), [&] { hub.unplug(1); });

  vtr::io::cancel_source stop;
  world.after(milliseconds(9000), [&] { stop.request_cancel(); });
  // guide: start
  static usb::any_scanner scanner(port, time);
  scanner.start();
  vtr::exec::run(time, show_scans(scanner, stop.token()), world, port);
  // guide: end
  port.shutdown();
}
