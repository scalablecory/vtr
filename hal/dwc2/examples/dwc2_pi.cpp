// What is plugged into a Raspberry Pi 3B, without an operating system? A start-up of your own
// calls it, with the memory from 0x3f00'0000 on mapped as device memory, the caches on and the
// counter set up (vtr::aarch64::init_counter).
#include "usb_list.hpp"
#include "why.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/dwc2/splits.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/regs/regs.hpp>

// guide: pi
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;
using ram = vtr::aarch64::noncoherent_memory; // the controller does not see the caches
using dma = vtr::machine::linear_dma_domain<ram>;
using usb_host = vtr::dwc2::host<vtr::dwc2::splits<registers>, dma>;

struct no_sleep { // the loop asks again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> look(usb_host& host, vtr::exec::executor& time, bool& good) {
  static vtr::paged_buffer_pool<> memory{2048};
  vtr::usb::hub_device hub(host, time, memory);
  vtr::usb::device board;
  const auto started = co_await start_hub(hub, board);
  if (!started) {
    vtr::aarch64::print("the board's hub: %s\n", text(started.error()));
    co_return;
  }
  good = co_await list_sockets(hub, &vtr::aarch64::print);
}

bool list_usb_of_pi() {
  constexpr std::uint64_t ram_on_the_bus = 0xc000'0000; // where devices find address 0
  alignas(64) static std::uint32_t words[16];
  // The program's only one: a second one could take a late answer to this one for its own.
  static pi::firmware<registers, ram> firmware(registers(0x3f00'b880), words, ram_on_the_bus);
  if (!firmware.set_power_domain(pi::power_device::usb_hcd, true))
    vtr::aarch64::print("USB: the firmware does not say that it has power\n"); // it may have

  static dma memory(dma::window{vtr::phys_addr{0}, vtr::dma_addr{ram_on_the_bus}, 1u << 30});
  static usb_host host;
  if (const auto started = host.init(registers(0x3f98'0000), memory); !started) {
    vtr::aarch64::print("USB: %s\n", why(started.error()));
    return false;
  }

  static vtr::aarch64::counter_clock clock;
  static vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  no_sleep idle;
  bool good = false;
  vtr::exec::run(executor, look(host, executor, good), idle, host);
  return good;
}
// guide: end
