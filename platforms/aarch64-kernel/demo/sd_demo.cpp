// The SD card on QEMU raspi3b (phase 13b, decision 0080): the Arasan SD host controller
// (hal/sdhci) at the tree's `brcm,bcm2835-sdhci` node, its base clock from the node's clock
// (the BCM2835's capabilities register does not give one), its interrupt bound through
// the BCM2835 controller, and the card driver (libraries/storage/sd) over it, the card
// raised to high speed. The card
// pins (GPIO 48 to 53) are given to the Arasan block (ALT3), as the `mmc` overlay does on a
// Pi 3B; QEMU's model routes the card to the SDHCI unless they are set to ALT0 (SDHOST).
//
// With VTR_SD_SDHOST (the rpi_3b_sdhost image) the card is on the chip's other controller
// instead: `brcm,bcm2835-sdhost` (hal/bcm2835's sdhost.hpp), the pins at ALT0, the core
// clock from the node's clock. QEMU's clock never changes; on a board the firmware can
// change the core clock, and config.txt must hold it (hal/bcm2835/README.md).
//
// The demo identifies the card, reads blocks across it one, eight and 128 at a time,
// checks each against the pattern qemu_run.py's --sd-pattern wrote (block i starts with i,
// then ((i * 131) ^ (j * 7) ^ (j >> 8)) & 0xff), writes two blocks and reads them back, and
// prints "sd demo ok". Without a card it reports that and exits with status 2.
#include "sd_check.hpp"

#include <cstring>
#include <optional>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sd/card.hpp>
#if defined(VTR_SD_SDHOST)
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/sdhost.hpp>
#else
#include <vtr/sd/high_speed.hpp>
#include <vtr/sdhci/sdhci.hpp>
#endif

namespace {
using namespace vtr;
using bus = regs::mmio_bus<>;
#if defined(VTR_SD_SDHOST)
using host_t = bcm2835::sdhost<bus>;
constexpr const char* controller = "brcm,bcm2835-sdhost";
#else
using host_t = sdhci::host<sdhci::bcm2835_emmc<bus>>;
constexpr const char* controller = "brcm,bcm2835-sdhci";
#endif
#if defined(VTR_SD_SDHOST)
using card_t = sd::card<host_t, exec::executor>;
#else
using card_t = sd::high_speed_card<host_t, exec::executor>;
#endif

constexpr unsigned sd_line = 4;
// 64 KiB leases: up to 128 blocks per request (the card driver's limit); each a run of the
// system pages on first use (decision 0113 item 7).
paged_buffer_pool<> pool{65536};
host_t hc;
bool all_ok = false;
int exit_status = 1;

task<void> service(platform::interrupt_source& irq, io::cancel_token stop) {
  for (;;) {
    auto r = co_await irq.wait(sd_line, stop);
    hc.poll();
    if (!r)
      co_return;
  }
}

// The checks are sd_check.hpp's, which the simulated twin (platforms/rpi-3b/sim_sd.cpp)
// runs too.
task<void> app(exec::executor& ex, platform::interrupt_source& irq, time::clock_ref clock) {
  io::cancel_source stop;
  exec::task_scope s(ex);
  s.spawn(service(irq, stop.token()));
  card_t card(hc, ex);
  const auto out = co_await sd_demo::run(card, hc, pool, &platform::print, clock);
  exit_status = static_cast<int>(out);
  all_ok = out == sd_demo::outcome::ok;
  stop.request_cancel();
  co_await s.join();
}

std::optional<devicetree::node> node_of(const char* compatible) {
  std::optional<devicetree::node> found;
  platform::tree().each_compatible(compatible, [&](const devicetree::node& n) {
    found = n;
    return false;
  });
  return found;
}

// The card's pins, GPIO 48 to 53, to the controller. For the Arasan block that is ALT3 (its
// SD1 signals): GPFSEL4 holds pins 40 to 49, GPFSEL5 pins 50 to 59, three bits each (BCM2835
// ARM Peripherals 6.1).
bool route_card_pins() {
  const auto& t = platform::tree();
  const auto g = node_of("brcm,bcm2835-gpio");
  const auto reg = g ? t.cpu_reg(*g, 0) : std::nullopt;
  if (!reg || !platform::map_mmio(phys_addr{reg->address}, 0x1000))
    return false;
#if defined(VTR_SD_SDHOST)
  bcm2835::gpio_bank<bus> bank(bus(reg->address));
  return bcm2835::route(bank, bcm2835::pin_groups::card_sdhost).has_value();
#else
  bus gpio(reg->address);
  constexpr std::uint32_t alt3 = 7, gpfsel4 = 0x10, gpfsel5 = 0x14;
  std::uint32_t f4 = gpio.read<std::uint32_t>(gpfsel4);
  for (unsigned pin : {48u, 49u})
    f4 = (f4 & ~(7u << (3 * (pin - 40)))) | (alt3 << (3 * (pin - 40)));
  gpio.write<std::uint32_t>(gpfsel4, f4);
  std::uint32_t f5 = gpio.read<std::uint32_t>(gpfsel5);
  for (unsigned pin : {50u, 51u, 52u, 53u})
    f5 = (f5 & ~(7u << (3 * (pin - 50)))) | (alt3 << (3 * (pin - 50)));
  gpio.write<std::uint32_t>(gpfsel5, f5);
  return true;
#endif
}

// The controller, its input clock `hz`; false when it does not come up.
bool start_controller(std::uint64_t address, std::uint32_t hz, time::clock_ref clock) {
#if defined(VTR_SD_SDHOST)
  hc.init(bus(address), clock, {.core_hz = hz}); // throws only for a clock it cannot divide
  platform::print("sd: SDHOST at 0x%llx, core clock %u Hz\n",
                  static_cast<unsigned long long>(address), hz);
#else
  sdhci::options o;
  o.base_clock_hz = hz;
  o.card_detect_broken = true; // the BCM2835's slot has no card detect to the controller
  if (auto r = hc.init(bus(address), clock, o); !r) {
    platform::print("sd: SDHCI init failed (%d)\n", static_cast<int>(r.error()));
    return false;
  }
  platform::print("sd: SDHCI spec version %u at 0x%llx, base clock %u Hz\n", hc.spec_version() + 1,
                  static_cast<unsigned long long>(address), hc.base_clock());
#endif
  return true;
}
} // namespace

int vtr::platform::app_main() noexcept {
  const auto& t = platform::tree();
  const auto n = node_of(controller);
  const auto reg = n ? t.cpu_reg(*n, 0) : std::nullopt;
  const auto spec = n ? t.interrupt(*n, 0) : std::nullopt;
  const auto rate = n ? t.clock_rate(*n, 0) : std::nullopt;
  if (!reg || !spec || !rate || !platform::map_mmio(phys_addr{reg->address}, 0x1000)) {
    platform::print("sd: no SD host controller in the tree\n");
    return 1;
  }
  if (!route_card_pins()) {
    platform::print("sd: no GPIO controller in the tree\n");
    return 1;
  }
  platform::clock clock; // outlives hc's use of it (shut down below)
  if (!start_controller(reg->address, static_cast<std::uint32_t>(*rate), time::clock_ref(clock)))
    return 1;
  exec::executor ex{time::clock_ref(clock)};
  platform::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  if (!platform::bind_irq(irq, *spec, sd_line)) {
    platform::print("sd: interrupt <%u %u> cannot be bound\n", spec->cells[0], spec->cells[1]);
    return 1;
  }
  platform::idle_source idle;
  exec::run(ex, app(ex, irq, time::clock_ref(clock)), idle, irq, hc);
  hc.shutdown();
  if (!all_ok)
    return exit_status;
  platform::print("sd demo ok\n");
  return 0;
}
