// The till of arm_scanner.hpp on a PC, over a model of the PL011's registers, with a second
// model as the scanner at the other end of the line.
#include "arm_scanner.hpp"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <vtr/arm/pl011_stream.hpp>
#include <vtr/arm/testing/pl011_model.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace uart = vtr::arm::pl011;

// The bench: the scanner, and a clock that goes on by a character's time at each step.
struct bench {
  struct clock {
    const bench* on;
    vtr::time::instant now() const noexcept { return on->time; }
  };
  vtr::arm::testing::pl011_model port, scanner;
  vtr::time::instant time{};

  bench() {
    port.peer = &scanner; // what the port sends, the scanner gets
    scanner.peer = &port;
  }
  void scan(std::string_view code) {
    for (const char digit : code)
      scanner.tx.push_back(static_cast<std::uint8_t>(digit));
    scanner.tx.push_back('\r');
  }
  void unplug() { scanner.break_pending = true; }
  void step() { // one character each way; a '#' arrives damaged
    port.step();
    if (!scanner.tx.empty() && scanner.tx.front() == '#') {
      scanner.tx.pop_front();
      port.receive(uart::dr_fe | '1');
    } else {
      scanner.step();
    }
    time = time + vtr::time::microseconds(1042); // at 9600 baud
  }
};

vtr::task<void> shop(auto& scanner, auto& buffers, std::optional<int>& out_taken) {
  out_taken = co_await till::take_codes(scanner, buffers, 3, [](std::string_view code) {
    std::printf("sold: %.*s\n", static_cast<int>(code.size()), code.data());
  });
}

int main() {
  bench desk;
  uart::port port(desk.port.bus(), bench::clock{&desk});
  if (!port.open(48'000'000, 9600)) // the clock that feeds the PL011, and the line's speed
    return 1;
  auto scanner = port.connect();

  vtr::fixed_buffer_pool<64, 2> buffers;
  std::optional<int> taken; // empty until the till is closed
  vtr::start_detached(shop(scanner, buffers, taken));

  desk.scan("4006381333931");
  desk.scan("400638#333931");
  desk.scan("5901234123457");
  desk.unplug();
  while (!taken) {
    desk.step();
    port.poll(); // on a board: when the PL011 raises its interrupt
  }
  std::printf("%d codes, %u beeps, %u damaged character\n", *taken,
              static_cast<unsigned>(desk.scanner.rx.size()),
              static_cast<unsigned>(port.counters().errors));
}
