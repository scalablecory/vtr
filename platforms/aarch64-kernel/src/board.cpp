// The board's devices, as the device tree names them: the console UART, the BCM2836 and
// BCM2835 interrupt controllers (their IRQ dispatch), the entropy source, power-off and
// reset through PSCI or the BCM2835 PM block, PCI configuration on virt.
#include "board_detail.hpp"
#include <new>
#include <string_view>
#include <vtr/bcm2835/aux_uart.hpp>
#include <vtr/bcm2835/intc.hpp>
#include <vtr/bcm2835/pm.hpp>
#include <vtr/bcm2835/rng.hpp>
#include <vtr/cadence/uart.hpp>
#include <vtr/random/siphash.hpp>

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

// The core's number on the BCM2836 local controller: its MPIDR's Aff0.
unsigned local_core(std::uint64_t mpidr) noexcept { return static_cast<unsigned>(mpidr & 0xff); }

// The BCM2836 local controller is the root on raspi3b: each core's IRQ shows its virtual
// timer (local line 3) and its mailbox 0 (local line 4: the doorbell), and the boot core's
// the BCM2835 controller (local line 8). A device line is masked when it fires and stays
// masked until its driver calls rearm_irq. At most 32 lines in one entry.
void bcm_irq() noexcept {
  const unsigned core = local_core(aarch64::this_mpidr());
  const std::uint32_t src = local.p->source(core);
  bool any = false;
  if (src & (1u << bcm2835::local_line::timer_virtual)) {
    aarch64::timer_interrupt();
    any = true;
  }
  if (src & (1u << bcm2835::local_line::mailbox0)) {
    // Cleared before the bits are taken: a ring after this raises the line again. The
    // clear is a Device store that may complete late (early write acknowledgement), and
    // the exchange that takes the bits orders only what follows it: without the DSB the
    // clear could land after a sender's set and erase its ring while its bit sits in the
    // doorbell word with nothing pending (P13B-5).
    local.p->clear(core, 0, local.p->mailbox(core, 0));
    cpu::dsb_sy();
    aarch64::doorbell_interrupt();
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

// A core start_cores started: its virtual timer and its doorbell mailbox to its IRQ.
void bcm_core_init(std::uint64_t mpidr) noexcept {
  const unsigned core = local_core(mpidr);
  (void)local.p->timer_irq(core, bcm2835::local_line::timer_virtual, true);
  (void)local.p->mailbox_irq(core, 0, true);
}
void bcm_wake(std::uint64_t mpidr) noexcept { local.p->send(local_core(mpidr), 0, 1); }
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
    m.core_init = &bcm_core_init;
    m.wake = &bcm_wake;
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
    const unsigned boot = local_core(aarch64::this_mpidr());
    local.make(bus(d.local_intc)).init(boot);
    armctrl.make(bus(d.armctrl)).init();
    bcm_core_init(aarch64::this_mpidr());
    local.p->clear(boot, 0, 0xffffffffu); // no stale doorbell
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
  if (line >= 64)
    return false;
  if (info().board.intc == board::intc_kind::gicv2) {
    if (s.count != 3 ||
        !(s.provider.compatible("arm,gic-400") || s.provider.compatible("arm,cortex-a15-gic")))
      return false;
    const auto w = aarch64::gic::decode_spi(s.cells[0], s.cells[1], s.cells[2]);
    return w.id && aarch64::bind_spi(w.id, line, w.edge);
  }
  if (!armctrl.p || s.count != 2 || !s.provider.compatible("brcm,bcm2836-armctrl-ic"))
    return false;
  if (s.cells[0] > 2 || s.cells[1] > 31)
    return false;
  const unsigned l = bcm2835::line(s.cells[0], s.cells[1]);
  if (l >= bcm2835::armctrl_lines || bound[l])
    return false;
  // Marked bound only once the controller took the line (a basic line past 7 is refused).
  bound[l] = static_cast<std::uint8_t>(line + 1);
  if (armctrl.p->enable(l))
    return true;
  bound[l] = 0;
  return false;
}

void rearm_irq(unsigned line) noexcept {
  using namespace detail;
  if (info().board.intc == board::intc_kind::gicv2) {
    aarch64::rearm_spi(line);
    return;
  }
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
enum class source_kind : std::uint8_t {
  unknown,
  cpu,
  bcm,
  seed,
  none
} kind = source_kind::unknown;

// The firmware's seed (decision 0066): /chosen/rng-seed, as U-Boot passes it and QEMU's
// virt makes it, here written by the test harness into the trees QEMU does not make. At
// least 32 bytes; the trees' placeholder (starting "vtr:") is no seed. Folded once into a
// 128-bit key (SipHash-2-4 of the whole seed under two fixed keys) and wiped from the
// tree, so nothing that reads the tree later (a kexec'd image, a dump) sees it; then
// SipHash-2-4 in counter mode, as random::seeded_source. A seed is only as good as the
// firmware that made it, and the stream is not reseeded: it keys the start-up secrets
// (ISN secret, DHCP xids, protocol delays), not long-term keys.
inline constexpr std::size_t min_seed_bytes = 32;
struct tree_seed_source {
  random::key k{0, 0};
  std::uint64_t counter = 0;
  bool fill(std::span<std::byte> out) noexcept {
    for (std::size_t i = 0; i < out.size(); i += 8) {
      const std::uint64_t w[1] = {counter++};
      const std::uint64_t v = random::siphash24_words(k, w);
      for (std::size_t j = 0; j < 8 && i + j < out.size(); ++j)
        out[i + j] = static_cast<std::byte>(v >> (8 * j));
    }
    return true;
  }
};
tree_seed_source seed_source;

bool take_tree_seed() noexcept {
  const auto chosen = tree().find_path("/chosen");
  if (!chosen)
    return false;
  const auto p = chosen->find("rng-seed");
  if (!p || p->value.size() < min_seed_bytes)
    return false;
  const std::string_view head(reinterpret_cast<const char*>(p->value.data()), 4);
  if (head == "vtr:")
    return false; // the placeholder: no harness wrote a seed
  seed_source.k = random::key{random::siphash24(random::key{0x7674722d73656564ull, 1}, p->value),
                              random::siphash24(random::key{0x7674722d73656564ull, 2}, p->value)};
  auto* bytes = const_cast<std::byte*>(p->value.data());
  for (std::size_t i = 0; i < p->value.size(); ++i)
    reinterpret_cast<volatile std::byte*>(bytes)[i] = std::byte{0};
  return true;
}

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
  kind = take_tree_seed() ? source_kind::seed : source_kind::none;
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
  case source_kind::seed:
    return seed_source.fill(out);
  default:
    return false;
  }
}

const char* entropy_name() noexcept {
  if (kind == source_kind::unknown)
    choose_source();
  switch (kind) {
  case source_kind::cpu:
    return "FEAT_RNG";
  case source_kind::bcm:
    return "bcm2835-rng";
  case source_kind::seed:
    return "rng-seed";
  default:
    return "none";
  }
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
