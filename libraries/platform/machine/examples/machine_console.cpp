// A console on a serial port, and what it costs when the far end stops reading. Port and far end
// are simulated, with a clock of their own.
#include <array>
#include <charconv>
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

class console {
public:
  explicit console(far_end& wire) : line_(uart{&wire}) {}
  void write(std::string_view text) {
    // Before each text: starts its wait, and says what was lost if the port takes text again.
    if (const std::uint64_t lost = line_.begin()) {
      std::array<char, 20> digits; // no heap: a console is written to where there is none
      const auto end = std::to_chars(digits.data(), digits.data() + digits.size(), lost).ptr;
      put("[");
      put(std::string_view(digits.data(), end));
      put(" characters lost]\n");
      line_.not_told(lost); // for next time, if the port has stalled on that very message
    }
    put(text);
  }
  // For a panic: waits for a stalled port once more.
  void last_words(std::string_view text) {
    line_.try_again();
    write(text);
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
  for (int us = 0; us < 5000; ++us)
    wire.pass_1us();
  timed("a line that is read", "vtr: 4 clients\n");

  while (!wire.queued.empty())
    wire.pass_1us();
  std::print("\nwhat the far end read:\n{}", wire.read);
}
