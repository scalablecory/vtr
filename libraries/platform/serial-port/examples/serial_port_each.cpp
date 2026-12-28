// A program that must know of each bad line reads the characters of the UART itself.
#include <cstdio>
#include <string>
#include <utility>
#include <vtr/serial/receiver.hpp>
#include <vtr/serial/testing/sim_receiver.hpp>

namespace serial = vtr::serial;

// guide: each
// Everything that came, in its order. For a protocol of your own, or a log of a bad cable.
void log_all(serial::receiver auto& uart) {
  std::string line;
  while (const auto got = uart.take()) {
    if (got->what == serial::flaw::damaged && got->placed)
      line += '?';
    else if (got->what == serial::flaw::line_break)
      line += "<break>";
    else if (got->what != serial::flaw::none)
      std::printf("since the last look something was lost or damaged\n");
    else if (got->value == '\n')
      std::printf("%s\n", std::exchange(line, {}).c_str());
    else
      line += got->value;
  }
}
// guide: end

int main() {
  serial::testing::sim_receiver uart;
  uart.arrive_together("12.5 kg\n1");
  uart.arrives({'2', serial::flaw::damaged});
  uart.arrive_together(".5\n");
  log_all(uart);
  uart.arrive_together("13.0 kg\n13.5 kg\n14.0 kg\n"); // more than it holds
  log_all(uart);
}
