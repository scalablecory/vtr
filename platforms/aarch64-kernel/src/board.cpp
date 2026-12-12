// The board's devices, as the device tree names them: the console UART, the BCM2836 and
// BCM2835 interrupt controllers (their IRQ dispatch), the entropy source, power-off and
// reset through PSCI or the BCM2835 PM block, PCI configuration on virt.
#include "board_detail.hpp"
#include <new>
#include <vtr/bcm2835/aux_uart.hpp>
#include <vtr/bcm2835/intc.hpp>
#include <vtr/bcm2835/pm.hpp>
#include <vtr/bcm2835/rng.hpp>
#include <vtr/cadence/uart.hpp>

namespace vtr::platform::detail {
namespace {
using bus = regs::mmio_bus<>;
constexpr std::uint32_t console_baud = 115200;

// Static storage built in place: no constructor runs at load.
template <class T>
struct slot {
  alignas(T) std::byte storage[sizeof(T)];
  T* p = nullptr;
  template <class... A>
  T& make(A&&... a) noexcept {
    p = new (storage) T(static_cast<A&&>(a)...);
    return *p;
  }
};

slot<bcm2835::aux_uart<bus, bus>> mini_uart;
slot<cadence::uart<bus>> cdns_uart;
slot<bcm2835::local_intc<bus>> local;
slot<bcm2835::armctrl<bus>> armctrl;
slot<bcm2835::pm<bus>> pm;
slot<bcm2835::rng<bus>> rng;

// armctrl line -> sink line + 1 (0: not bound).
std::uint8_t bound[bcm2835::armctrl_lines] = {};

bool put_mini(char c) noexcept { return mini_uart.p->put(c); }
bool put_cadence(char c) noexcept { return cdns_uart.p->put(c); }

volatile void* map(std::uint64_t base, std::uint64_t size) noexcept {
  return base ? aarch64::map_mmio(phys_addr{base}, size) : nullptr;
}

// The BCM2836 local controller is the root on raspi3b: core 0's IRQ shows its virtual
// timer (local line 3) and the BCM2835 controller (local line 8). A device line is masked
// when it fires and stays masked until its driver calls rearm_irq. At most 32 lines in
// one entry.
void bcm_irq() noexcept {
  const std::uint32_t src = local.p->source(0);
  bool any = false;
  if (src & (1u << bcm2835::local_line::timer_virtual)) {
    aarch64::timer_interrupt();
    any = true;
  }
  if (src & (1u << bcm2835::local_line::gpu)) {
    for (int n = 0; n < 32; ++n) {
      const auto l = armctrl.p->next_pending();
      if (!l)
        break;
      any = true;
      (void)armctrl.p->disable(*l);
      if (bound[*l])
        aarch64::device_interrupt(bound[*l] - 1u);
      else
        aarch64::foreign_interrupt();
    }
  }
  if (!any)
    aarch64::spurious_interrupt();
}
} // namespace

void console_setup() noexcept {
  const auto& d = boot_state().board;
  switch (d.console) {
  case board::console_kind::pl011:
    aarch64::console_init(d.console_base);
    break;
  case board::console_kind::bcm2835_aux:
    if (map(d.console_base, 0x40) && map(d.console_aux, 8)) {
      mini_uart.make(bus(d.console_aux), bus(d.console_base)); // the AUX block, then the UART
      if (mini_uart.p->init(d.console_clock_hz ? d.console_clock_hz : 250'000'000, console_baud))
        aarch64::console_init(&put_mini);
    }
    break;
  case board::console_kind::cadence:
    if (map(d.console_base, 0x1000)) {
      cdns_uart.make(bus(d.console_base));
      if (cdns_uart.p->init(d.console_clock_hz ? d.console_clock_hz : 100'000'000, console_baud))
        aarch64::console_init(&put_cadence);
    }
    break;
  case board::console_kind::none:
    break;
  }
}

aarch64::machine_description machine_for(const board::description& d) noexcept {
  aarch64::machine_description m;
  if (d.console == board::console_kind::pl011)
    m.uart = d.console_base;
  if (d.intc == board::intc_kind::gicv2) {
    m.gicd = d.gicd;
    m.gicc = d.gicc;
    m.v2m = d.v2m;
    m.timer_ppi = d.timer_ppi;
  } else if (d.intc == board::intc_kind::bcm2836) {
    m.irq = &bcm_irq;
  }
  m.psci = d.psci;
  m.psci_hvc = d.psci_hvc;
  return m;
}

void board_setup() noexcept {
  const auto& d = boot_state().board;
  if (d.intc == board::intc_kind::bcm2836) {
    if (!map(d.local_intc, 0x100) || !map(d.armctrl, 0x200))
      panic("the BCM2836 and BCM2835 interrupt controllers cannot be mapped");
    local.make(bus(d.local_intc)).init(0);
    armctrl.make(bus(d.armctrl)).init();
    (void)local.p->timer_irq(0, bcm2835::local_line::timer_virtual, true);
  }
  if (d.pm && map(d.pm, 0x114))
    pm.make(bus(d.pm));
}

void early_failure() noexcept {
  aarch64::semihosting_exit(35);
  asm volatile("b vtr_kernel_park");
  __builtin_unreachable();
}
} // namespace vtr::platform::detail

namespace vtr::platform {

bool bind_irq(const devicetree::blob::specifier& s, unsigned line) noexcept {
  using namespace detail;
  if (line >= 64 || !armctrl.p || s.count != 2 || !s.provider.compatible("brcm,bcm2836-armctrl-ic"))
    return false;
  const unsigned l = bcm2835::line(s.cells[0], s.cells[1]);
  if (s.cells[0] > 2 || s.cells[1] > 31 || l >= bcm2835::armctrl_lines)
    return false;
  bound[l] = static_cast<std::uint8_t>(line + 1);
  return armctrl.p->enable(l);
}

void rearm_irq(unsigned line) noexcept {
  using namespace detail;
  if (!armctrl.p)
    return;
  for (unsigned l = 0; l < bcm2835::armctrl_lines; ++l)
    if (bound[l] == line + 1)
      (void)armctrl.p->enable(l);
}

namespace {
using bcm_source = random::hardware_source<bcm2835::rng_hw<detail::bus>>;
detail::slot<aarch64::cpu_entropy> cpu_source;
detail::slot<bcm_source> bcm_entropy;
enum class source_kind : std::uint8_t { unknown, cpu, bcm, none } kind = source_kind::unknown;

void choose_source() noexcept {
  if (cpu::has_rndr()) {
    cpu_source.make();
    kind = source_kind::cpu;
    return;
  }
  const auto& d = info().board;
  if (d.rng && detail::map(d.rng, 0x10)) {
    auto& dev = detail::rng.make(detail::bus(d.rng));
    dev.init();
    bcm_entropy.make(bcm2835::rng_hw<detail::bus>{&dev});
    kind = source_kind::bcm;
    return;
  }
  kind = source_kind::none;
}
} // namespace

bool board_entropy::fill(std::span<std::byte> out) noexcept {
  if (kind == source_kind::unknown)
    choose_source();
  switch (kind) {
  case source_kind::cpu:
    return cpu_source.p->fill(out);
  case source_kind::bcm:
    return bcm_entropy.p->fill(out);
  default:
    return false;
  }
}

const char* entropy_name() noexcept {
  if (kind == source_kind::unknown)
    choose_source();
  return kind == source_kind::cpu ? "FEAT_RNG" : kind == source_kind::bcm ? "bcm2835-rng" : "none";
}

[[noreturn]] void finish(int status) noexcept {
  cpu::irq_disable();
  const auto irqs = aarch64::interrupts_taken();
  print("vtr: finished with status %d (timer irqs %llu, device irqs %llu)\n", status,
        static_cast<unsigned long long>(irqs.timer), static_cast<unsigned long long>(irqs.device));
  aarch64::semihosting_exit(status == 0 ? 33 : 35);
  aarch64::system_off();
  if (detail::pm.p)
    detail::pm.p->power_off();
  for (;;)
    cpu::wfi();
}

void reset() noexcept {
  if (detail::pm.p) {
    detail::pm.p->reset();
    for (int i = 0; i < 1000000; ++i) // ten watchdog ticks: 160 us
      cpu::pause();
  }
  aarch64::system_reset();
}

config_access pci_config() noexcept { return {}; }

} // namespace vtr::platform
