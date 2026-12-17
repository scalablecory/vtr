// The SD card on QEMU raspi3b (phase 13b, decision 0080): the Arasan SD host controller
// (hal/sdhci) at the tree's `brcm,bcm2835-sdhci` node, its base clock from the node's clock
// (the BCM2835's capabilities register does not give one), its interrupt bound through
// the BCM2835 controller, and the card driver (libraries/storage/sd) over it. The card
// pins (GPIO 48 to 53) are given to the Arasan block (ALT3), as the `mmc` overlay does on a
// Pi 3B; QEMU's model routes the card to the SDHCI unless they are set to ALT0 (SDHOST).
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
#include <vtr/sdhci/sdhci.hpp>

namespace {
using namespace vtr;
using bus = regs::mmio_bus<>;
using host_t = sdhci::host<bus>;
using card_t = sd::card<host_t, exec::executor>;

constexpr unsigned sd_line = 4;
// 64 KiB leases: up to 128 blocks per request (the card driver's limit); each a run of the
// system pages on first use (decision 0113 item 7).
paged_buffer_pool<> pool{65536};
host_t hc;
bool all_ok = false;
int exit_status = 1;

task<void> service(exec::interrupt_source& irq, io::cancel_token stop) {
  for (;;) {
    auto r = co_await irq.wait(sd_line, stop);
    hc.poll();
    platform::rearm_irq(sd_line);
    if (!r)
      co_return;
  }
}

// The checks are sd_check.hpp's, which the simulated twin (platforms/rpi-3b/sim_sd.cpp)
// runs too.
task<void> app(exec::executor& ex, exec::interrupt_source& irq, time::clock_ref clock) {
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

// GPIO 48 to 53 to ALT3 (the Arasan block's SD1 signals): GPFSEL4 holds pins 40 to 49,
// GPFSEL5 pins 50 to 59, three bits each (BCM2835 ARM Peripherals 6.1).
bool route_card_pins() {
  const auto& t = platform::tree();
  const auto g = node_of("brcm,bcm2835-gpio");
  const auto reg = g ? t.cpu_reg(*g, 0) : std::nullopt;
  if (!reg || !platform::map_mmio(phys_addr{reg->address}, 0x1000))
    return false;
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
}
} // namespace

int vtr::platform::app_main() noexcept {
  const auto& t = platform::tree();
  const auto n = node_of("brcm,bcm2835-sdhci");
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
  sdhci::options o;
  o.base_clock_hz = static_cast<std::uint32_t>(*rate);
  o.card_detect_broken = true; // the BCM2835's slot has no card detect to the controller
  platform::clock clock;       // outlives hc's use of it (shut down below)
  if (auto r = hc.init(bus(reg->address), time::clock_ref(clock), o); !r) {
    platform::print("sd: SDHCI init failed (%d)\n", static_cast<int>(r.error()));
    return 1;
  }
  platform::print("sd: SDHCI spec version %u at 0x%llx, base clock %u Hz\n", hc.spec_version() + 1,
                  static_cast<unsigned long long>(reg->address), hc.base_clock());
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  if (!platform::bind_irq(*spec, sd_line)) {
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
