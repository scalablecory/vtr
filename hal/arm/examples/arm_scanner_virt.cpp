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
#include <vtr/exec/when_any.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

// guide: board
namespace a64 = vtr::aarch64;
using serial_port = vtr::arm::pl011::port<vtr::regs::mmio_bus<>, a64::counter_clock>;

constexpr std::uintptr_t registers = 0x0900'0000; // from the board's manual or device tree
constexpr std::uint64_t feeding_clock = 24'000'000;
constexpr std::uint32_t interrupt = 33; // the GIC's number for it
constexpr unsigned line = 3;            // the number that this program gives it

// Serves the port after each interrupt. The wait lets the port raise the next.
vtr::task<void> serve(serial_port& port, a64::interrupt_source& raised,
                      vtr::io::cancel_token stop) {
  while (co_await raised.wait(line, stop))
    port.poll();
}

vtr::task<void> open_till(serial_port& port, int wanted, void (*sell)(std::string_view code),
                          int& out_taken) {
  auto scanner = port.connect();
  vtr::paged_buffer_pool<> buffers{64};
  constexpr std::string_view open = "scan now\r\n"; // what came before `port.open` may be lost
  auto text = buffers.try_acquire();
  std::ranges::copy(std::as_bytes(std::span(open)), text.append(open.size()).begin());
  co_await vtr::io::write_all(scanner, std::move(text));
  out_taken = co_await till::take_codes(scanner, buffers, wanted, sell);
}

vtr::task<void> run_till(serial_port& port, a64::interrupt_source& raised, int wanted,
                         void (*sell)(std::string_view code), int& out_taken) {
  vtr::io::cancel_source closed;
  co_await vtr::exec::when_any(closed, serve(port, raised, closed.token()),
                               open_till(port, wanted, sell, out_taken));
}

// Sells `wanted` products. Returns how many were sold, or -1 if the port cannot be used.
int till_on_virt(int wanted, void (*sell)(std::string_view code)) {
  a64::counter_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  a64::interrupt_source raised(executor);
  a64::set_interrupt_sink(&raised);
  static bool bound = false; // once: an interrupt is bound for as long as the program runs
  if (!bound)
    bound = a64::bind_level_spi(raised, interrupt, line);

  serial_port port(vtr::regs::mmio_bus<>(registers), clock);
  port.set_kick([](void*) noexcept { a64::self_interrupt(line); }, nullptr);
  int taken = -1;
  if (bound && port.open(feeding_clock, 9600)) {
    a64::idle_source idle; // stops the processor until an interrupt
    vtr::exec::run(executor, run_till(port, raised, wanted, sell, taken), idle, raised);
    port.stop();
  }
  a64::set_interrupt_sink(nullptr); // on every way out: `raised` ends here
  return taken;
}
// guide: end
