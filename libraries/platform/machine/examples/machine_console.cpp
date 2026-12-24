// A console on a serial port, and what it costs when the far end stops reading. Port and far end
// are simulated, with a clock of their own.
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/serial_line.hpp>

namespace machine = vtr::machine;

// The far end takes a byte out of the port each 87 us, as at 115200 baud, or takes none.
struct far_end {
  std::uint64_t now_us = 0;
  int queued = 0;
  bool reading = true;
  std::string text;
};

// The port: what your board's UART has to answer.
struct uart {
  far_end* wire;
  bool room() noexcept { return wire->queued < 16; }
  void send(std::uint8_t byte) noexcept {
    ++wire->queued;
    wire->text += static_cast<char>(byte);
  }
  std::uint64_t ticks() noexcept { return wire->now_us; }
  std::uint64_t stall_ticks() noexcept { return 100'000; } // 100 ms
  void pause() noexcept {                                  // time passes
    if (++wire->now_us % 87 == 0 && wire->reading && wire->queued > 0)
      --wire->queued;
  }
};

class console {
public:
  explicit console(far_end& wire) : line_(uart{&wire}) {}
  void write(std::string_view text) {
    if (const std::uint64_t lost = line_.begin()) { // the port takes text again
      put("[" + std::to_string(lost) + " characters lost]\n");
      line_.not_told(lost); // counts them again if that did not get through either
    }
    put(text);
  }

private:
  void put(std::string_view text) {
    for (const char c : text)
      line_.put(c);
  }
  machine::serial_line<uart> line_;
};
static_assert(machine::console<console>);

int main() {
  far_end wire;
  console out(wire);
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
  wire.queued = 0;
  timed("a line that is read", "vtr: 4 clients\n");

  std::print("\nwhat arrived:\n{}", wire.text);
}
