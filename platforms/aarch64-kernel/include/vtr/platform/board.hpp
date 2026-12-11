// What the AArch64 kernel-image platform needs from a board's device tree, read the same
// way on every machine it boots on (QEMU raspi3b, raspi4b, virt, xlnx-zcu102; the boards
// of phase 15): every address is the CPU's (translated through the buses' `ranges`), the
// interrupt controller and console are chosen by `compatible`, the mailbox's DMA offset
// comes from `dma-ranges`, and clock rates from the clock providers. Nothing here is a
// board constant. Header-only and free of instructions: the host tests read the QEMU
// trees with it (tests/board_test.cpp).
#pragma once

#include <cstdint>
#include <vtr/devicetree/devicetree.hpp>

namespace vtr::platform::board {

enum class console_kind : std::uint8_t { none, pl011, bcm2835_aux, cadence };
enum class intc_kind : std::uint8_t { none, gicv2, bcm2836 };

inline constexpr unsigned max_memory = 4;

struct range {
  std::uint64_t base = 0, size = 0;
};

struct description {
  // /compatible's first string, /model (spans into the tree).
  std::string_view compatible, model;
  range memory[max_memory];
  unsigned memory_count = 0, memory_ignored = 0;
  unsigned cpus = 0;
  // Console: /chosen stdout-path (an alias or a path), else the first PL011.
  console_kind console = console_kind::none;
  std::uint64_t console_base = 0, console_aux = 0; // aux: the BCM2835 AUX block
  std::uint64_t console_clock_hz = 0;
  // Interrupts.
  intc_kind intc = intc_kind::none;
  std::uint64_t gicd = 0, gicc = 0, v2m = 0;
  unsigned timer_ppi = 27;
  std::uint64_t armctrl = 0, local_intc = 0;
  // PSCI.
  bool psci = false, psci_hvc = true;
  // BCM2835-family blocks (0: absent).
  std::uint64_t mailbox = 0, mailbox_dma_offset = 0, rng = 0, pm = 0, system_timer = 0;
  std::uint64_t sdhci = 0, sdhost = 0, usb = 0, gem = 0;
  // Spin-table release addresses of the cpu nodes (0 where the method is not spin-table).
  std::uint64_t release[8] = {};
  const char* problem = nullptr;
};

namespace detail {
inline std::optional<devicetree::node> first(const devicetree::blob& t,
                                             std::string_view compatible) noexcept {
  std::optional<devicetree::node> found;
  t.each_compatible(compatible, [&](const devicetree::node& n) {
    const auto s = n.find("status");
    if (s && s->string() && *s->string() != "okay" && *s->string() != "ok")
      return true; // disabled
    found = n;
    return false;
  });
  return found;
}
inline std::uint64_t base(const devicetree::blob& t, std::string_view compatible,
                          std::size_t i = 0) noexcept {
  const auto n = first(t, compatible);
  const auto r = n ? t.cpu_reg(*n, i) : std::nullopt;
  return r ? r->address : 0;
}
} // namespace detail

inline description describe(const devicetree::blob& t) noexcept {
  namespace dt = devicetree;
  description d;
  if (const auto c = t.root().find("compatible"))
    d.compatible = c->string().value_or("");
  if (const auto m = t.root().find("model"))
    d.model = m->string().value_or("");

  // Memory: every device_type "memory" node at the root, every reg entry.
  t.root().each_child([&](const dt::node& n) {
    const auto ty = n.find("device_type");
    if (!ty || ty->string() != std::string_view("memory"))
      return true;
    for (std::size_t i = 0;; ++i) {
      const auto r = n.reg(i);
      if (!r)
        break;
      if (r->size == 0)
        continue;
      if (d.memory_count == max_memory)
        ++d.memory_ignored;
      else
        d.memory[d.memory_count++] = {r->address, r->size};
    }
    return true;
  });

  if (const auto cpus = t.find_path("/cpus"))
    cpus->each_child([&](const dt::node& c) {
      const auto ty = c.find("device_type");
      if (!ty || ty->string() != std::string_view("cpu"))
        return true;
      const auto m = c.find("enable-method");
      const auto rel = c.find("cpu-release-addr");
      if (d.cpus < 8 && m && m->string() == std::string_view("spin-table") && rel)
        d.release[d.cpus] = rel->number(0, 2).value_or(0);
      ++d.cpus;
      return true;
    });

  // Console.
  std::optional<dt::node> out;
  if (const auto chosen = t.find_path("/chosen"))
    if (const auto p = chosen->find("stdout-path"))
      if (const auto s = p->string())
        out = t.resolve(*s);
  if (!out)
    out = detail::first(t, "arm,pl011");
  if (out) {
    const auto r = t.cpu_reg(*out, 0);
    if (r && out->compatible("arm,pl011")) {
      d.console = console_kind::pl011;
      d.console_base = r->address;
    } else if (r && out->compatible("brcm,bcm2835-aux-uart")) {
      d.console = console_kind::bcm2835_aux;
      d.console_base = r->address;
      if (const auto c = t.clock(*out, 0))
        if (const auto a = t.cpu_reg(c->provider, 0))
          d.console_aux = a->address;
      d.console_clock_hz = t.clock_rate(*out, 0).value_or(0);
    } else if (r && out->compatible("cdns,uart-r1p12")) {
      d.console = console_kind::cadence;
      d.console_base = r->address;
      d.console_clock_hz = t.clock_rate(*out, 0).value_or(0);
    }
  }

  // Interrupt controller: a GICv2 (GIC-400, QEMU's cortex-a15-gic) with its v2m frame, or
  // the BCM2836 local controller with the BCM2835 one chained to it.
  std::optional<dt::node> gic = detail::first(t, "arm,gic-400");
  if (!gic)
    gic = detail::first(t, "arm,cortex-a15-gic");
  if (gic) {
    const auto dist = t.cpu_reg(*gic, 0), cpu = t.cpu_reg(*gic, 1);
    if (dist && cpu) {
      d.intc = intc_kind::gicv2;
      d.gicd = dist->address;
      d.gicc = cpu->address;
    }
    gic->each_child([&](const dt::node& c) {
      if (c.compatible("arm,gic-v2m-frame"))
        if (const auto r = t.cpu_reg(c, 0))
          d.v2m = r->address;
      return d.v2m == 0;
    });
  } else if (const auto l = detail::first(t, "brcm,bcm2836-l1-intc")) {
    d.local_intc = t.cpu_reg(*l, 0) ? t.cpu_reg(*l, 0)->address : 0;
    d.armctrl = detail::base(t, "brcm,bcm2836-armctrl-ic");
    if (d.local_intc && d.armctrl)
      d.intc = intc_kind::bcm2836;
  }
  if (d.intc == intc_kind::none) {
    d.problem = detail::first(t, "arm,gic-v3") ? "GICv3 is not supported yet"
                                               : "no supported interrupt controller";
  }
  // The virtual timer: the third of the timer's four interrupts. On a GIC, a PPI's
  // (type, number, flags) gives INTID 16 + number; on the BCM2836 it is local line 3.
  for (const char* c : {"arm,armv8-timer", "arm,armv7-timer"}) {
    if (const auto n = detail::first(t, c))
      if (const auto s = t.interrupt(*n, 2);
          s && s->count == 3 && s->cells[0] == 1 && s->cells[1] < 16)
        d.timer_ppi = 16 + s->cells[1];
  }

  for (const char* c : {"arm,psci-1.0", "arm,psci-0.2"})
    if (const auto n = detail::first(t, c)) {
      d.psci = true;
      const auto m = n->find("method");
      d.psci_hvc = !(m && m->string() == std::string_view("smc"));
    }

  if (const auto mb = detail::first(t, "brcm,bcm2835-mbox")) {
    d.mailbox = t.cpu_reg(*mb, 0) ? t.cpu_reg(*mb, 0)->address : 0;
    // The bus address the VideoCore sees for physical 0 (dma-ranges; 0 for a 1:1 bus).
    d.mailbox_dma_offset = t.dma_address(*mb, 0).value_or(0);
  }
  d.rng = detail::base(t, "brcm,bcm2835-rng");
  d.pm = detail::base(t, "brcm,bcm2835-pm-wdt");
  d.system_timer = detail::base(t, "brcm,bcm2835-system-timer");
  d.sdhci = detail::base(t, "brcm,bcm2835-sdhci");
  if (!d.sdhci)
    d.sdhci = detail::base(t, "brcm,bcm2711-emmc2");
  d.sdhost = detail::base(t, "brcm,bcm2835-sdhost");
  d.usb = detail::base(t, "brcm,bcm2708-usb");
  if (!d.usb)
    d.usb = detail::base(t, "brcm,bcm2835-usb");
  d.gem = detail::base(t, "cdns,gem");
  return d;
}

} // namespace vtr::platform::board
