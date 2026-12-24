// Wakes a PC from a Raspberry Pi 3B without an operating system. A start-up of your own calls it,
// with the memory from 0x3f00'0000 on mapped as device memory, the caches on and the counter set
// up (vtr::aarch64::init_counter).
#include "wake.hpp"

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

vtr::task<void> morning(network_socket<usb_host>& socket, vtr::buffer_pool& buffers,
                        vtr::exec::executor& loop, vtr::io::mac_address who, bool& awake) {
  awake = co_await wake(socket, buffers, loop, who);
}

// Call it once.
bool wake_from_pi(vtr::io::mac_address who) {
  constexpr std::uint64_t ram_on_the_bus = 0xc000'0000; // where devices find address 0
  alignas(64) static std::uint32_t words[16];
  static pi::firmware<registers, ram> firmware(registers(0x3f00'b880), words, ram_on_the_bus);
  if (!firmware.set_power_domain(pi::power_device::usb_hcd, true))
    vtr::aarch64::print("USB: the firmware does not say that it has power\n"); // it may have
  const auto own = firmware.mac_address();
  if (!own) {
    vtr::aarch64::print("the firmware does not say the Pi's own address\n");
    return false;
  }

  static dma memory(dma::window{vtr::phys_addr{0}, vtr::dma_addr{ram_on_the_bus}, 1u << 30});
  static usb_host host;
  if (!host.init(registers(0x3f98'0000), memory)) {
    vtr::aarch64::print("the USB controller does not start\n");
    return false;
  }

  static vtr::aarch64::counter_clock clock;
  static vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  static vtr::paged_buffer_pool<> buffers{2048};
  static network_socket<usb_host> socket(host, loop, buffers);
  socket.card.use_address({*own});

  no_sleep idle;
  bool awake = false;
  vtr::exec::run(loop, morning(socket, buffers, loop, who, awake), idle, host);
  return awake;
}
// guide: end
