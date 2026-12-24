// The board's side of usb_typing.hpp: a keyboard on the USB port of a Raspberry Pi 3A+ or
// Zero 2 W without an operating system. A start-up of your own calls it once, with the memory
// from 0x3f00'0000 on mapped as device memory and the caches on.
#include "usb_typing.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/machine/machine.hpp>

// guide: board
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;
using ram = vtr::aarch64::noncoherent_memory; // the USB block does not see the caches
using dma = vtr::machine::linear_dma_domain<ram>;

struct no_sleep { // the loop asks again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> keep(vtr::task<vtr::io::error> work, vtr::io::error& out_end) {
  out_end = co_await std::move(work);
}

vtr::io::error typing_on_pi(void (*put)(char), vtr::io::cancel_token stop) {
  constexpr std::uint64_t ram_on_the_bus = 0xc000'0000; // where devices find address 0
  alignas(64) static std::uint32_t words[16];
  pi::firmware<registers, ram> firmware(registers(0x3f00'b880), words, ram_on_the_bus);
  if (!firmware.set_power_domain(pi::power_device::usb_hcd, true))
    return vtr::io::error::io_failure;

  static dma memory(dma::window{vtr::phys_addr{0}, vtr::dma_addr{ram_on_the_bus}, 1u << 30});
  static vtr::dwc2::host<registers, dma> port;
  if (!port.init(registers(0x3f98'0000), memory))
    return vtr::io::error::io_failure;

  static pi::system_clock<registers> clock{registers(0x3f00'3000)};
  static vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  static keyboard_port<vtr::dwc2::host<registers, dma>> on;
  no_sleep idle;
  auto end = vtr::io::error::io_failure;
  vtr::exec::run(executor, keep(typing(port, executor, on, put, stop), end), idle, port);
  return end;
}
// guide: end
