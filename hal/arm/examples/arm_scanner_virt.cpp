// The board's side of arm_scanner.hpp: the serial port of QEMU's virt board, without an
// operating system. A start-up of your own calls it, with the port's registers mapped as
// device memory and the interrupt controller set up.
#include "arm_scanner.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/arm/pl011_stream.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

// guide: board
namespace a64 = vtr::aarch64;
using serial_port = vtr::arm::pl011::port<vtr::regs::mmio_bus<>, a64::counter_clock>;

constexpr std::uintptr_t registers = 0x0900'0000; // from the board's manual or device tree
constexpr std::uint64_t feeding_clock = 24'000'000;
constexpr std::uint32_t interrupt = 33; // the GIC's number for it
constexpr unsigned line = 3;            // the number that this program gives it

// Serves the port when it raised its interrupt, and lets it raise the next.
struct serial_interrupts {
  vtr::exec::interrupt_source& raised;
  serial_port& port;
  bool poll() noexcept {
    const bool any = raised.poll();
    if (any) {
      port.poll();
      a64::rearm_spi(line);
    }
    return any;
  }
};

vtr::task<void> open_till(auto& scanner, auto& buffers, int wanted,
                          void (*sell)(std::string_view code), int& out_taken) {
  constexpr std::string_view open = "scan now\r\n"; // what came before `port.open` may be lost
  auto text = buffers.try_acquire();
  std::ranges::copy(std::as_bytes(std::span(open)), text.append(open.size()).begin());
  co_await vtr::io::write_all(scanner, std::move(text));
  out_taken = co_await till::take_codes(scanner, buffers, wanted, sell);
}

// Once, when the program starts: an interrupt is bound for as long as the program runs.
bool bind_scanner() { return a64::bind_spi(interrupt, line, /*edge=*/false); }

// Sells `wanted` products. Returns how many were sold, or -1 if the port cannot be used.
int till_on_virt(int wanted, void (*sell)(std::string_view code)) {
  a64::counter_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::exec::interrupt_source raised(executor);
  a64::set_interrupt_sink(&raised);

  serial_port port(vtr::regs::mmio_bus<>(registers), clock);
  port.set_kick([](void*) noexcept { a64::self_interrupt(line); }, nullptr);
  int taken = -1;
  if (port.open(feeding_clock, 9600)) {
    auto scanner = port.connect();
    vtr::paged_buffer_pool<> buffers{64};
    serial_interrupts serial{raised, port};
    a64::idle_source idle; // stops the processor until an interrupt
    vtr::exec::run(executor, open_till(scanner, buffers, wanted, sell, taken), idle, serial);
    port.stop();
  }
  a64::set_interrupt_sink(nullptr); // on every way out: `raised` ends here
  return taken;
}
// guide: end
