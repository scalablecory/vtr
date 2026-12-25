// A command line on a board's serial port. Here the port is a register model, and somebody types.
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <string_view>
#include <vtr/cadence/uart.hpp>
#include <vtr/regs/sim.hpp>

namespace {

// The bench: what is typed waits in `typed`, and what the program says goes to standard output.
struct terminal {
  using space = vtr::regs::sim_space<8>;
  std::deque<char> typed{};
  space registers{};

  terminal() {
    namespace uart = vtr::cadence::uart_regs;
    registers.add<uart::cr>(0, nullptr, [](void*, space::slot& now, std::uint64_t) noexcept {
      now.value = uart::rxen | uart::txen; // a reset is over at once
    });
    registers.add<uart::mr>();
    registers.add<uart::idr>();
    registers.add<uart::baudgen>();
    registers.add<uart::bauddiv>();
    registers.add<uart::sr>(
        0,
        [](void* self, space::slot&) noexcept -> std::uint64_t {
          return static_cast<terminal*>(self)->typed.empty() ? 2 : 0; // 2: nothing has come
        },
        nullptr, this);
    registers.add<uart::fifo>(
        0,
        [](void* self, space::slot&) noexcept -> std::uint64_t {
          auto& waiting = static_cast<terminal*>(self)->typed;
          const char next = waiting.front();
          waiting.pop_front();
          return static_cast<unsigned char>(next);
        },
        [](void*, space::slot&, std::uint64_t sent) noexcept {
          std::putchar(static_cast<int>(sent));
        },
        this);
  }
};

// guide: serial
template <class Port>
void say(Port& port, std::string_view text) {
  for (const char c : text) {
    if (c == '\n')
      port.put('\r'); // a terminal wants both
    port.put(c);
  }
}

// Reads what has been typed, and answers each whole line. Call it now and then.
template <class Port>
void serve(Port& port, std::string& line) {
  for (int c = port.get(); c >= 0; c = port.get()) {
    if (c == '\n')
      continue;      // some terminals send it after the Enter key
    if (c != '\r') { // the Enter key
      if (line.size() < 80)
        line.push_back(static_cast<char>(c));
      continue;
    }
    if (line == "hello")
      say(port, "hello yourself\n");
    else
      say(port, "I only know hello\n");
    line.clear();
  }
}
// guide: end

} // namespace

int main() {
  terminal bench;
  // guide: start
  // On a ZCU102: vtr::regs::mmio_bus<>(0xff00'0000), and a clock of 100 MHz.
  vtr::cadence::uart port(bench.registers.bus());
  if (!port.init(100'000'000, 115'200))
    return 1; // the clock cannot make this speed, or the port does not come out of its reset
  say(port, "ready\n");
  std::string line;
  // guide: end
  for (const char c : std::string_view("hello\rreboot\r"))
    bench.typed.push_back(c);
  serve(port, line);
}
