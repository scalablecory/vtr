// What the AArch64 kernel-image platform needs from a board's device tree, read the same
// way on every machine it boots on (QEMU raspi3b, raspi4b, virt, xlnx-zcu102; the boards
// of phase 15): every address is the CPU's (translated through the buses' `ranges`), the
// interrupt controller and console are chosen by `compatible`, the mailbox's DMA offset
// comes from `dma-ranges`, and clock rates from the clock providers. Nothing here is a
// board constant. Header-only and free of instructions: the host tests read the QEMU
// trees with it (tests/board_test.cpp).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/devicetree/devicetree.hpp>
#include <vtr/pci/pci.hpp>

namespace vtr::platform::board {

enum class console_kind : std::uint8_t { none, pl011, bcm2835_aux, cadence };
enum class intc_kind : std::uint8_t { none, gicv2, bcm2836 };

inline constexpr unsigned max_memory = 4;
// Reservations kept: the header's /memreserve/ entries and /reserved-memory's regions.
// A tree with more is a problem (the boot stops): memory the firmware keeps must never
// be handed out, so none can be dropped.
inline constexpr unsigned max_reserved = 16;
// RAM below this is never mapped or handed out: address 0 faults, and the spin tables and
// the firmware's stubs live there.
inline constexpr std::uint64_t low_reserve = 64 * 1024;

struct range {
  std::uint64_t base = 0, size = 0;
  [[nodiscard]] constexpr std::uint64_t end() const noexcept { return base + size; }
};

struct description {
  // /compatible's first string, /model (spans into the tree).
  std::string_view compatible, model;
  range memory[max_memory];
  unsigned memory_count = 0, memory_ignored = 0;
  range reserved[max_reserved];
  unsigned reserved_count = 0;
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

  // Reservations (decision 0050: free memory is the tree's memory less the image, the
  // tree and these): the header's block, and every /reserved-memory child with a reg
  // (those with only a size ask the OS to place them: nothing is there yet). A region
  // whose address does not translate is kept untranslated: reserving too much is safe.
  const auto keep = [&](std::uint64_t base, std::uint64_t size) {
    if (size == 0)
      return;
    if (d.reserved_count == max_reserved)
      d.problem = "more memory reservations in the device tree than max_reserved";
    else
      d.reserved[d.reserved_count++] = {base, size};
  };
  for (std::size_t i = 0;; ++i) {
    const auto r = t.reservation(i);
    if (!r)
      break;
    keep(r->address, r->size);
  }
  if (const auto rm = t.find_path("/reserved-memory"))
    rm->each_child([&](const dt::node& c) {
      for (std::size_t i = 0;; ++i) {
        auto r = t.cpu_reg(c, i);
        if (!r)
          r = c.reg(i);
        if (!r)
          break;
        keep(r->address, r->size);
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
  if (d.intc == intc_kind::none && !d.problem) {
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

namespace detail {
constexpr std::uint64_t page_down(std::uint64_t a) noexcept { return a & ~std::uint64_t{4095}; }
constexpr std::uint64_t page_up(std::uint64_t a) noexcept {
  return a > ~std::uint64_t{4095} ? ~std::uint64_t{4095} : (a + 4095) & ~std::uint64_t{4095};
}
// [base, base + size) with the end saturated (a hostile size cannot wrap).
constexpr std::uint64_t end_of(const range& r) noexcept {
  return r.size > ~std::uint64_t{0} - r.base ? ~std::uint64_t{0} : r.base + r.size;
}
} // namespace detail

// The memory the platform may hand out: each memory range, in whole pages, clipped to
// [low, high), less the image, the tree and every reservation (each widened to whole
// pages); f(base, size) for each piece, in the memory ranges' order and each range's
// pieces in address order.
template <class F>
void each_free(const description& d, range image, range tree, std::uint64_t low, std::uint64_t high,
               F&& f) noexcept {
  struct hole {
    std::uint64_t a = 0, b = 0;
  };
  hole holes[2 + max_reserved];
  unsigned n = 0;
  const auto add = [&](const range& r) {
    if (r.size)
      holes[n++] = {detail::page_down(r.base), detail::page_up(detail::end_of(r))};
  };
  add(image);
  add(tree);
  for (unsigned i = 0; i < d.reserved_count && i < max_reserved; ++i)
    add(d.reserved[i]);
  for (unsigned i = 1; i < n; ++i) // by start: a handful of entries
    for (unsigned j = i; j > 0 && holes[j].a < holes[j - 1].a; --j) {
      const hole h = holes[j];
      holes[j] = holes[j - 1];
      holes[j - 1] = h;
    }
  for (unsigned m = 0; m < d.memory_count && m < max_memory; ++m) {
    std::uint64_t a = detail::page_up(d.memory[m].base),
                  b = detail::page_down(detail::end_of(d.memory[m]));
    if (a < low)
      a = low;
    if (b > high)
      b = high;
    std::uint64_t at = a;
    for (unsigned i = 0; i < n && at < b; ++i) {
      const hole& h = holes[i];
      if (h.b <= at || h.a >= b)
        continue;
      if (h.a > at)
        f(at, h.a - at);
      at = h.b;
    }
    if (at < b)
      f(at, b - at);
  }
}

// Whether a spin table's release address may be written: 8-byte aligned and not zero,
// outside the image and the tree, and outside the memory the platform hands out (in RAM
// it must lie below `low` or inside a reservation). A tree naming the image, the page
// tables or a heap page would otherwise have eight bytes written over it.
inline bool release_allowed(const description& d, std::uint64_t at, range image, range tree,
                            std::uint64_t low) noexcept {
  if (at == 0 || (at & 7) || at > ~std::uint64_t{0} - 8)
    return false;
  const auto overlaps = [&](const range& r) { return at < detail::end_of(r) && at + 8 > r.base; };
  if (overlaps(image) || overlaps(tree))
    return false;
  if (at + 8 <= low)
    return true;
  bool in_ram = false;
  for (unsigned m = 0; m < d.memory_count && m < max_memory; ++m)
    in_ram = in_ram || overlaps(d.memory[m]);
  if (!in_ram)
    return true;
  for (unsigned i = 0; i < d.reserved_count && i < max_reserved; ++i)
    if (at >= d.reserved[i].base && at + 8 <= detail::end_of(d.reserved[i]))
      return true;
  return false;
}

// A core the platform can start: its MPIDR affinity (the cpu node's reg) and, for a spin
// table, its release address (0: PSCI).
struct startable {
  std::uint64_t mpidr = 0, release = 0;
};
// The cpu nodes the platform can start into `out`, the boot core (`boot_mpidr`) first,
// at most N: those whose method is PSCI (with PSCI in the tree) or a spin table whose
// release address release_allowed takes. A node naming a core already listed (the same
// reg), or a release address already taken, is skipped: a core released twice would
// never answer the second time.
template <std::size_t N>
unsigned startable_cores(const devicetree::blob& t, const description& d, std::uint64_t boot_mpidr,
                         range image, range tree, startable (&out)[N]) noexcept {
  out[0] = {boot_mpidr, 0};
  unsigned n = 1;
  const auto cpus = t.find_path("/cpus");
  if (!cpus)
    return n;
  cpus->each_child([&](const devicetree::node& c) {
    const auto type = c.find("device_type");
    const auto method = c.find("enable-method");
    const auto reg = c.reg(0);
    if (!type || type->string() != std::string_view("cpu") || !reg || !method)
      return n < N;
    for (unsigned i = 0; i < n; ++i)
      if (out[i].mpidr == reg->address)
        return n < N;
    const auto m = method->string();
    if (m == std::string_view("psci") && d.psci) {
      out[n++] = {reg->address, 0};
    } else if (m == std::string_view("spin-table")) {
      const auto rel = c.find("cpu-release-addr");
      const std::uint64_t at = rel ? rel->number(0, 2).value_or(0) : 0;
      bool taken = false;
      for (unsigned i = 1; i < n; ++i)
        taken = taken || out[i].release == at;
      if (!taken && release_allowed(d, at, image, tree, low_reserve))
        out[n++] = {reg->address, at};
    }
    return n < N;
  });
  return n;
}

// The firmware's entropy seed, /chosen/rng-seed (decision 0066): its bytes if it holds
// at least min_seed_bytes, is not our trees' placeholder (a string starting "vtr:", which
// QEMU replaces with random bytes when it loads the tree and a board's bootloader must
// replace too) and is not one byte repeated (a firmware that zeroed or never filled it,
// or a seed already wiped by wipe_seed), else empty.
inline constexpr std::size_t min_seed_bytes = 32;
inline std::span<const std::byte> rng_seed(const devicetree::blob& t) noexcept {
  const auto chosen = t.find_path("/chosen");
  const auto p = chosen ? chosen->find("rng-seed") : std::nullopt;
  if (!p || p->value.size() < min_seed_bytes)
    return {};
  if (std::string_view(reinterpret_cast<const char*>(p->value.data()), 4) == "vtr:")
    return {};
  bool varies = false;
  for (const std::byte b : p->value)
    varies = varies || b != p->value[0];
  if (!varies)
    return {};
  return p->value;
}
// Zeroes a seed in the tree once it has been taken (volatile stores: the tree is read
// again, by a later image or a dump, and the compiler must not drop them as dead). The
// tree is the platform's own copy in RAM; rng_seed refuses the zeroed property after.
inline void wipe_seed(std::span<const std::byte> seed) noexcept {
  auto* bytes = const_cast<std::byte*>(seed.data());
  for (std::size_t i = 0; i < seed.size(); ++i)
    reinterpret_cast<volatile std::byte*>(bytes)[i] = std::byte{0};
}

// The first Cadence GEM the tree enables (detail::first: status "okay" or none; a ZynqMP
// tree lists all four GEMs, those the board does not wire disabled), with what a
// composition needs to drive it.
struct gem_node {
  std::uint64_t base = 0;
  std::optional<devicetree::blob::specifier> irq; // its first interrupt (queue 0)
  // The MDIO address of the PHY its phy-handle names: -1 without a phy-handle (the
  // composition scans the port), -2 for one that names no node with an address of 0 to
  // 31 (the tree is wrong: the composition stops rather than guess).
  int phy = -1;
  std::uint64_t pclk_hz = 0; // the rate of its clock named "pclk"; 0: not given
};
inline std::optional<gem_node> find_gem(const devicetree::blob& t) noexcept {
  const auto n = detail::first(t, "cdns,gem");
  const auto r = n ? t.cpu_reg(*n, 0) : std::nullopt;
  if (!r)
    return std::nullopt;
  gem_node g;
  g.base = r->address;
  g.irq = t.interrupt(*n, 0);
  if (const auto h = n->find("phy-handle")) {
    g.phy = -2;
    const auto ph = h->cell(0);
    const auto p = ph ? t.by_phandle(*ph) : std::nullopt;
    const auto a = p ? p->reg(0) : std::nullopt;
    if (a && a->address <= 31)
      g.phy = static_cast<int>(a->address);
  }
  if (const auto names = n->find("clock-names")) {
    std::string_view rest(reinterpret_cast<const char*>(names->value.data()), names->value.size());
    for (std::size_t i = 0; !rest.empty(); ++i) {
      const auto z = rest.find('\0');
      if (z == std::string_view::npos)
        break;
      if (rest.substr(0, z) == "pclk") {
        g.pclk_hz = t.clock_rate(*n, i).value_or(0);
        break;
      }
      rest.remove_prefix(z + 1);
    }
  }
  return g;
}

// The PCIe host bridge (pci-host-ecam-generic: QEMU's virt), as enumeration needs it
// (decision 0090): its ECAM window (CPU address), the buses it decodes (bus-range,
// clipped to the ECAM window's 1 MiB a bus), its windows from `ranges` by space (I/O,
// 32-bit and 64-bit memory; those past pci::host_bridge::max_windows counted and left
// out), and what its DMA goes through: `dma-coherent`, no IOMMU (`iommu-map`) and no
// `dma-ranges` (or an identity one) is the identity, coherent domain the platform offers.
struct pci_host {
  devicetree::node node;
  std::uint64_t ecam = 0, ecam_size = 0;
  std::uint8_t first_bus = 0, last_bus = 0;
  pci::host_bridge bridge{};
  unsigned windows_ignored = 0;
  bool coherent = false, iommu = false, dma_identity = true;
};
inline std::optional<pci_host> find_pci_host(const devicetree::blob& t) noexcept {
  const auto n = detail::first(t, "pci-host-ecam-generic");
  const auto r = n ? t.cpu_reg(*n, 0) : std::nullopt;
  if (!r || r->size < (1u << 20))
    return std::nullopt;
  pci_host h;
  h.node = *n;
  h.ecam = r->address;
  h.ecam_size = r->size > (256ull << 20) ? 256ull << 20 : r->size;
  unsigned first = 0, last = 255;
  if (const auto br = n->find("bus-range")) {
    first = br->cell(0).value_or(0);
    last = br->cell(1).value_or(255);
  }
  // The ECAM window starts at the first bus (PCIe 6.0 7.2.2) and holds size >> 20 buses.
  // pci::ecam_access numbers buses from the window's start, so a bus range that does not
  // start at 0 is not supported (no such host on the machines here).
  const std::uint64_t buses = h.ecam_size >> 20;
  if (first != 0 || last < first)
    return std::nullopt;
  if (last > 255)
    last = 255;
  if (last - first + 1 > buses)
    last = first + static_cast<unsigned>(buses) - 1;
  h.first_bus = static_cast<std::uint8_t>(first);
  h.last_bus = static_cast<std::uint8_t>(last);
  // ranges: space code 1 is I/O, 2 32-bit memory, 3 64-bit memory (IEEE 1275 PCI binding).
  for (std::size_t i = 0;; ++i) {
    const auto w = n->range(i);
    if (!w)
      break;
    const unsigned space = (w->child_hi >> 24) & 3;
    if (space == 0)
      continue; // configuration space: ECAM is in reg
    const pci::window_kind k = space == 1   ? pci::window_kind::io
                               : space == 2 ? pci::window_kind::memory
                                            : pci::window_kind::memory64;
    if (!h.bridge.add({bus_addr{w->child}, phys_addr{w->parent}, w->size}, k))
      ++h.windows_ignored;
  }
  h.coherent = n->find("dma-coherent").has_value();
  h.iommu = n->find("iommu-map").has_value() || n->find("iommus").has_value();
  if (const auto d = n->find("dma-ranges"); d && !d->value.empty()) {
    for (std::size_t i = 0;; ++i) {
      const auto w = n->dma_range(i);
      if (!w)
        break;
      h.dma_identity = h.dma_identity && w->child == w->parent;
    }
  }
  return h;
}

// The child unit address interrupt-map matches for a PCI function (phys.hi: bus,
// device, function; mid and low zero).
inline std::array<std::uint32_t, 3> pci_unit(pci::address a) noexcept {
  return {std::uint32_t{a.bus} << 16 | std::uint32_t{a.device} << 11 |
              std::uint32_t{a.function} << 8,
          0, 0};
}

} // namespace vtr::platform::board
