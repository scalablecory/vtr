// Tests the sender against a serial port that is slower than the program: a model whose FIFO
// fills up. Then three mistakes that the simulated chip notices.
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/regs/wait.hpp>

using namespace vtr::regs;

struct data : reg<0x00, std::uint32_t, access::wo> {};
struct flags : reg<0x18, std::uint32_t, access::ro> {
  static constexpr bit<5> fifo_full{};
};

bool send(auto& uart, std::string_view text, auto& clock) {
  for (const unsigned char c : text) {
    if (!wait_until(uart, flags::fifo_full, false, 5000u, clock)) // microseconds
      return false;
    uart.write(data{}, c);
  }
  return true;
}

// guide: model
// A UART with a FIFO of 32 bytes, of which one goes out in the time of ten looks at the flags.
// It has its own time, so the test takes none.
struct uart_model {
  sim_space<2> chip;
  std::string line; // what went into the FIFO
  int queued = 0, looks = 0, lost = 0;
  unsigned now() noexcept { return static_cast<unsigned>(looks) * 100; } // microseconds

  uart_model() {
    chip.add(data{}, on_write([this](std::uint32_t byte) {
               if (queued == 32) {
                 ++lost;
                 return;
               }
               ++queued;
               line += static_cast<char>(byte);
             }));
    chip.add(flags{}, on_read([this] {
               if (++looks % 10 == 0 && queued > 0)
                 --queued;
               return flags::fifo_full(queued == 32);
             }));
  }
  uart_model(const uart_model&) = delete; // the chip holds a pointer to it
};
// guide: end

int main() {
  const std::string page(200, 'x');

  // guide: test
  uart_model port;
  block uart(port.chip.bus());
  const bool sent = send(uart, page, port);
  std::println("{}: {} bytes arrived, {} lost, {} looks", sent ? "sent" : "stuck", port.line.size(),
               port.lost, port.looks);

  uart_model hasty; // the same without a look at the flags
  block unchecked(hasty.chip.bus());
  for (const unsigned char c : page)
    unchecked.write(data{}, c);
  std::println("in haste: {} bytes arrived, {} lost", hasty.line.size(), hasty.lost);
  // guide: end

  // guide: faults
  struct misplaced : reg<0x1c, std::uint32_t, access::ro> {}; // the flags are at 0x18
  const std::uint32_t nothing = uart.read(misplaced{}).raw();
  uart.bus().write<std::uint32_t>(flags::offset, 0);
  uart.bus().read<std::uint8_t>(data::offset);

  const sim_fault first = port.chip.first_fault();
  std::println("{} faults; the first at +{:02x}: {}, read as {:08x}", port.chip.faults(),
               first.offset, describe(first.kind), nothing);
  // guide: end
}
