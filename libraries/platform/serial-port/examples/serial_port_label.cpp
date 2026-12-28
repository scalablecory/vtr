// A parcel gets its label: the scale is asked for the weight, and the label printer has the text.
// Both UARTs, the scale and the printer are simulated.
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/serial/port.hpp>
#include <vtr/serial/testing/sim_receiver.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/time/time.hpp>

namespace serial = vtr::serial;
using vtr::time::milliseconds;
using vtr::time::seconds;

// guide: label
vtr::task<void> label_parcel(auto& time, auto& scale, auto& printer, int number) {
  std::array<char, 32> room;
  try {
    const auto weight = co_await scale.ask(time, "S\r\n", room, seconds(2));
    if (!weight) {
      std::printf("parcel %d: the scale does not answer\n", number);
      co_return;
    }
    const std::string label =
        "Parcel " + std::to_string(number) + "\r\n" + std::string(*weight) + "\r\n";
    co_await printer.write(time, label);
    std::printf("parcel %d: %.*s\n", number, static_cast<int>(weight->size()), weight->data());
  } catch (const vtr::io_failure& failed) {
    std::printf("parcel %d: no label, %s\n", number, failed.what());
  }
}
// guide: end

int main() {
  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  serial::testing::sim_receiver scale_uart;
  serial::testing::sim_receiver printer_uart;
  serial::port<serial::testing::sim_receiver&> scale(time, scale_uart);
  serial::port<serial::testing::sim_receiver&> printer(time, printer_uart);
  scale_uart.sends_in_time(world);
  printer_uart.sends_in_time(world);
  scale_uart.on_line = [&](std::string_view asked) {
    if (asked == "S")
      world.after(milliseconds(200), [&] { scale_uart.sends(world, "12.50 kg\r\n"); });
  };
  printer_uart.on_line = [](std::string_view line) {
    std::printf("  [ %-10.*s ]\n", static_cast<int>(line.size()), line.data());
  };

  scale.start();
  printer.start();
  vtr::exec::run(
      time,
      [](auto& loop, auto& on, auto& to, auto& scale_wire, auto& printer_wire) -> vtr::task<void> {
        co_await label_parcel(loop, on, to, 17);
        scale_wire.on_line = nullptr; // somebody pulls its cable
        co_await label_parcel(loop, on, to, 18);
        scale_wire.on_line = [&](std::string_view) { scale_wire.arrive_together("0.35 kg\r\n"); };
        printer_wire.stands_still = true;
        co_await label_parcel(loop, on, to, 19);
      }(time, scale, printer, scale_uart, printer_uart),
      world, scale, printer);
}
