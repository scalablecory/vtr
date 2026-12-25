// A console on a serial port, and what it costs when the far end stops reading. Port and far end
// are simulated, with a clock of their own.
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vtr/machine/console_on.hpp>

namespace machine = vtr::machine;

// The far end takes a byte out of the port each 87 us, as at 115200 baud, or takes none.
struct far_end {
  std::uint64_t now_us = 0;
  std::string queued; // in the port, at most 16 bytes
  bool reading = true;
  std::string read;

  void pass_1us() {
    if (++now_us % 87 == 0 && reading && !queued.empty()) {
      read += queued.front();
      queued.erase(0, 1);
    }
  }
};

// The port: what your board's UART has to answer.
struct uart {
  far_end* wire;
  bool room() noexcept { return wire->queued.size() < 16; }
  void send(std::uint8_t byte) noexcept { wire->queued += static_cast<char>(byte); }
  std::uint64_t ticks() noexcept { return wire->now_us; }
  std::uint64_t stall_ticks() noexcept { return 100'000; } // 100 ms
  void pause() noexcept { wire->pass_1us(); }
};

int main() {
  far_end wire;
  machine::console_on out(uart{&wire});
  const auto timed = [&](std::string_view what, std::string_view text) {
    const std::uint64_t start = wire.now_us;
    out.write(text);
    std::println("{}: {:.1f} ms", what, static_cast<double>(wire.now_us - start) / 1000);
  };

  timed("a line", "vtr: network up, 192.0.2.7\n");
  wire.reading = false; // somebody closes the terminal
  timed("the first line that nobody reads", "vtr: 1 client\n");
  timed("the next", "vtr: 2 clients\n");
  timed("and the next", "vtr: 3 clients\n");
  wire.reading = true;
  for (int us = 0; us < 5000; ++us)
    wire.pass_1us();
  timed("a line that is read", "vtr: 4 clients\n");

  while (!wire.queued.empty())
    wire.pass_1us();
  std::print("\nwhat the far end read:\n{}", wire.read);
}
