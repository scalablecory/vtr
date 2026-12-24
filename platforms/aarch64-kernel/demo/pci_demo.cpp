// PCIe enumeration on QEMU's virt (phase 13f, decision 0090), with a topology of root
// ports, a PCIe-to-PCI bridge, a PCI bridge and devices behind them (the test's
// --device arguments):
// - pci::assign numbers the buses and places every BAR and bridge window from the host's
//   `ranges`; each function and window is printed and checked against the windows above it
//   (inside, aligned, disjoint) and against its registers;
// - the link state of every PCIe port;
// - the e1000e (behind root port 00:01.0) raises an interrupt by its Interrupt Cause Set
//   register three ways: INTx through the swizzle and the host's interrupt-map to a GIC
//   SPI, MSI and MSI-X through the GICv2m frame;
// - AER: error reporting enabled on every PCIe function; with VTR_PCI_AER the test injects
//   a correctable error at a switch's downstream port through QEMU's monitor and the root
//   port's AER root registers must name that port as the source;
// - a secondary bus reset of the NIC's root port (BAR0 back to 0), bounded, then the
//   subtree restored (BAR0 back, the NIC answering);
// - the DMA domain the platform offers its functions.
#include <vtr/exec/event_loop.hpp>
#include <vtr/pci/pcie.hpp>
#include <vtr/pci/topology.hpp>
#include <vtr/platform/platform.hpp>

using namespace vtr;

namespace {
using ull = unsigned long long;
using cfg = platform::config_access;

pci::topology<32> topo;

void addr(char* out, pci::address a) {
  platform::format(out, 16, "%02x:%02x.%x", a.bus, a.device, a.function);
}

const char* space_name(pci::space k) {
  return k == pci::space::io ? "io" : k == pci::space::memory ? "mem" : "pref";
}

// The windows a resource of node i must lie in, by space.
bool inside_parent(const pci::resources& r, std::size_t i, const pci::resource& x) {
  const auto p = topo[i].parent;
  std::uint64_t base, end;
  if (p == pci::node::none) {
    const pci::aperture* a[] = {&r.io, &r.memory, &r.prefetchable};
    base = a[static_cast<unsigned>(x.kind)]->base;
    end = a[static_cast<unsigned>(x.kind)]->end();
  } else {
    const auto& w = topo[p].window[static_cast<unsigned>(x.kind)];
    if (!w.assigned)
      return false;
    base = w.base;
    end = w.base + w.size;
  }
  return x.base >= base && x.base + x.size <= end && x.base % x.align == 0;
}

// Prints the topology and checks it; the number of problems found.
unsigned show_and_check(cfg& c, const pci::resources& r) {
  unsigned bad = 0;
  for (std::size_t i = 0; i < topo.size(); ++i) {
    const auto& n = topo[i];
    char a[16];
    addr(a, n.addr);
    platform::print("pci: %s %04x:%04x class %06x%s\n", a, n.vendor, n.device_id, n.class_code,
                    n.bridge() ? " bridge" : "");
    pci::device<cfg> d(c, n.addr);
    for (unsigned b = 0; b < 6; ++b) {
      const auto& x = n.bar[b];
      if (!x.present())
        continue;
      platform::print("pci:   BAR%u %s 0x%llx+0x%llx%s\n", b, space_name(x.kind),
                      static_cast<ull>(x.base), static_cast<ull>(x.size),
                      x.assigned ? "" : " (unassigned)");
      const auto rb = d.read_bar(b);
      if (!x.assigned || !inside_parent(r, i, x) || rb.base.value != x.base || rb.size != x.size)
        ++bad;
    }
    if (!n.bridge())
      continue;
    platform::print("pci:   buses %u-%u\n", n.secondary, n.subordinate);
    for (const auto& w : n.window)
      if (w.present()) {
        platform::print("pci:   window %s 0x%llx+0x%llx\n", space_name(w.kind),
                        static_cast<ull>(w.base), static_cast<ull>(w.size));
        if (!w.assigned || !inside_parent(r, i, w))
          ++bad;
      }
    // Siblings' windows of one space are disjoint.
    for (std::size_t j = 0; j < i; ++j)
      if (topo[j].parent == n.parent && topo[j].bridge())
        for (unsigned s = 0; s < pci::space_count; ++s) {
          const auto &x = n.window[s], &y = topo[j].window[s];
          if (x.present() && y.present() && x.base < y.base + y.size && y.base < x.base + x.size)
            ++bad;
        }
  }
  return bad;
}

void links(cfg& c) {
  static const char* const types[] = {"endpoint",
                                      "legacy endpoint",
                                      "?",
                                      "?",
                                      "root port",
                                      "upstream port",
                                      "downstream port",
                                      "PCIe-to-PCI bridge",
                                      "PCI-to-PCIe bridge",
                                      "RC endpoint",
                                      "RC event collector"};
  for (const auto& n : topo) {
    if (!n.pcie_cap)
      continue;
    const pci::device<cfg> d(c, n.addr);
    char a[16];
    addr(a, n.addr);
    const unsigned t = static_cast<unsigned>(n.type);
    const auto l = pci::read_link(d);
    if (!l) {
      platform::print("pci link: %s %s, no link\n", a, t < 11 ? types[t] : "?");
      continue;
    }
    platform::print("pci link: %s %s, %u MT/s x%u (up to %u MT/s x%u), %s\n", a,
                    t < 11 ? types[t] : "?", pci::speed_mtps(l->speed), l->width,
                    pci::speed_mtps(l->max_speed), l->max_width,
                    !l->active_reporting ? "active not reported"
                    : l->active          ? "active"
                                         : "down");
  }
}

// The e1000e's registers (82574L datasheet 10.2.4): interrupt causes, their set, mask set
// and clear, and the MSI-X vector of the "other" causes.
namespace nic_reg {
constexpr unsigned status = 0x08, icr = 0xc0, ics = 0xc8, ims = 0xd0, imc = 0xd8, ivar = 0xe4;
constexpr std::uint32_t lsc = 1u << 2, other = 1u << 24;
} // namespace nic_reg

struct waiter {
  platform::interrupt_source& irq;
  platform::clock clock{};
  platform::idle_source idle{};
  // Whether sink line `line` was raised within 2 s.
  bool wait(unsigned line) {
    const auto deadline = clock.now() + time::milliseconds(2000);
    const auto bit = exec::interrupt_word{1} << line;
    while (!(irq.pending_word().load(std::memory_order_acquire) & bit)) {
      if (clock.now() >= deadline)
        return false;
      idle.wait(deadline);
    }
    irq.pending_word().fetch_and(~bit, std::memory_order_acq_rel);
    return true;
  }
};

std::uint64_t now_us() { return static_cast<std::uint64_t>(platform::clock{}.now().ns) / 1000; }
void sleep_us(std::uint64_t us) {
  const std::uint64_t end = now_us() + us;
  while (now_us() < end) {
  }
}

bool nic_interrupts(cfg& c, std::size_t i, waiter& w) {
  const auto& n = topo[i];
  pci::device<cfg> d(c, n.addr);
  const auto& b0 = n.bar[0];
  const auto phys = platform::pci_bridge().to_phys(bus_addr{b0.base}, 0x20000);
  auto* regs = phys && b0.size >= 0x20000
                   ? static_cast<volatile std::uint32_t*>(platform::map_mmio(*phys, 0x20000))
                   : nullptr;
  if (!regs || !n.complete()) {
    platform::print("pci: the e1000e's BAR0 cannot be mapped\n");
    return false;
  }
  d.set_command(pci::cmd::memory | pci::cmd::bus_master);
  const auto reg = [&](unsigned off) -> volatile std::uint32_t& { return regs[off / 4]; };
  // A read whose value is dropped: `(void)reg(x)` would not read (a call is not one of
  // the expressions whose discarded volatile value is loaded).
  const auto clear_causes = [&] {
    const std::uint32_t icr = regs[nic_reg::icr / 4];
    static_cast<void>(icr);
  };
  platform::print("pci: e1000e STATUS 0x%08x\n", reg(nic_reg::status));
  bool ok = true;

  // INTx: INTA of 01:00.0 swizzled to its root port's slot, then the interrupt-map.
  const auto route = topo.intx(i);
  constexpr unsigned intx_line = 1, msi_line = 2, msix_line = 3;
  const bool bound = route && platform::pci_bind_intx(w.irq, *route, intx_line);
  reg(nic_reg::imc) = ~0u;
  clear_causes();
  reg(nic_reg::ims) = nic_reg::lsc;
  reg(nic_reg::ics) = nic_reg::lsc;
  const bool intx = bound && w.wait(intx_line);
  clear_causes();                 // deasserts INTA
  platform::rearm_irq(intx_line); // this waiter is no co_await, which would do it
  platform::print("pci irq: INTx pin %c at 00:%02x.0: %s\n", route ? 'A' + route->pin - 1 : '?',
                  route ? route->root.device : 0, intx ? "raised" : "not raised");
  ok &= intx;

  // MSI through the v2m frame.
  pci::msi_info m;
  bool msi = false;
  if (d.read_msi(m)) {
    const auto msg = platform::msi_for_line(msi_line);
    if (d.enable_msi(m, msg.address, msg.data)) {
      reg(nic_reg::ics) = nic_reg::lsc;
      msi = w.wait(msi_line);
      clear_causes();
      d.disable_msi(m);
    }
  }
  platform::print("pci irq: MSI: %s\n", msi ? "raised" : "not raised");
  ok &= msi;

  // MSI-X: the table in its BAR, entry 0 for the "other" causes (IVAR, 10.2.4.9).
  pci::msix_info x;
  bool msix = false;
  if (d.read_msix(x) && x.table_fits(d.read_bar(x.table_bar))) {
    const auto& tb = n.bar[x.table_bar];
    const auto tp = platform::pci_bridge().to_phys(bus_addr{tb.base + x.table_offset},
                                                   std::uint64_t{x.table_size} * 16);
    auto* table = tp ? static_cast<volatile std::uint32_t*>(
                           platform::map_mmio(*tp, std::uint64_t{x.table_size} * 16))
                     : nullptr;
    if (table) {
      const auto msg = platform::msi_for_line(msix_line);
      pci::write_msix_entry(table, 0, msg.address.value, msg.data);
      d.enable_msix(x, true);
      reg(nic_reg::ivar) = (0u | 0x8u) << 16; // other causes: vector 0, valid
      reg(nic_reg::ims) = nic_reg::lsc | nic_reg::other;
      reg(nic_reg::ics) = nic_reg::lsc | nic_reg::other;
      msix = w.wait(msix_line);
      reg(nic_reg::imc) = ~0u;
      clear_causes();
      d.enable_msix(x, false);
    }
  }
  platform::print("pci irq: MSI-X: %s\n", msix ? "raised" : "not raised");
  ok &= msix;
  return ok;
}

#ifdef VTR_PCI_AER
// The test injects a correctable error (QEMU's pcie_aer_inject_error) at the switch's
// downstream port 08:00.0; the error message crosses the switch's upstream port to root
// port 00:06.0, whose AER root registers record it. (QEMU's e1000e, igb and NVMe have
// read-only reporting enables, so only its ports send error messages.)
bool aer(cfg& c, pci::address port, pci::address source) {
  pci::device<cfg> rp(c, port);
  platform::print("pci aer: ready for an error\n");
  const std::uint64_t until = now_us() + 20'000'000;
  pci::error_report r;
  do {
    r = pci::read_errors(rp);
    if (r.root_status & 1)
      break;
    sleep_us(10'000);
  } while (now_us() < until);
  const auto src = pci::source_address(r.correctable_source);
  char a[16];
  addr(a, src);
  platform::print("pci aer: root status 0x%x, correctable error from %s\n", r.root_status, a);
  pci::device<cfg> d(c, source);
  const auto e = pci::read_errors(d);
  platform::print("pci aer: the source's correctable status 0x%x\n", e.correctable);
  pci::clear_errors(d, e);
  pci::clear_errors(rp, r);
  const bool cleared = !(pci::read_errors(rp).root_status & 1) && !pci::read_errors(d).correctable;
  platform::print("pci aer: %s\n", cleared ? "cleared" : "still set");
  return (r.root_status & 1) && src == source && e.correctable != 0 && cleared;
}
#endif

bool reset_and_restore(cfg& c, std::size_t port, std::size_t nic) {
  pci::device<cfg> rp(c, topo[port].addr);
  pci::device<cfg> d(c, topo[nic].addr);
  const std::uint32_t before = d.read32(pci::reg::bar0);
  const std::uint64_t start = now_us();
  const auto st = pci::reset_secondary_bus(rp, now_us, sleep_us);
  const std::uint64_t took = now_us() - start;
  const std::uint32_t after = d.read32(pci::reg::bar0);
  const unsigned missing = pci::restore_subtree(c, topo, port, now_us, sleep_us);
  const std::uint32_t restored = d.read32(pci::reg::bar0);
  platform::print("pci reset: state %u after %llu ms; BAR0 0x%08x, after reset 0x%08x, "
                  "restored 0x%08x\n",
                  static_cast<unsigned>(st), static_cast<ull>(took / 1000), before, after,
                  restored);
  return st == pci::reset_state::done && took >= 100'000 && took < 2'000'000 && after == 0 &&
         missing == 0 && restored == before && d.vendor() == 0x8086;
}
} // namespace

int vtr::platform::app_main() noexcept {
  cfg c = platform::pci_config();
  if (!platform::pci_host()) {
    print("pci: no PCIe host bridge in the tree\n");
    return 1;
  }
  const auto r = platform::pci_resources();
  print("pci: host ECAM 0x%llx, buses %u-%u, io 0x%llx+0x%llx, mem 0x%llx+0x%llx, "
        "pref 0x%llx+0x%llx\n",
        static_cast<ull>(platform::pci_host()->ecam), r.first_bus, r.last_bus,
        static_cast<ull>(r.io.base), static_cast<ull>(r.io.size), static_cast<ull>(r.memory.base),
        static_cast<ull>(r.memory.size), static_cast<ull>(r.prefetchable.base),
        static_cast<ull>(r.prefetchable.size));
  const auto res = pci::assign(c, r, topo);
  const unsigned bad = show_and_check(c, r);
  print("pci: %u functions, %u bridges, buses 0-%u, %u unassigned, %u dropped, %u layout "
        "problems\n",
        res.functions, res.bridges, res.last_bus, res.unassigned, res.dropped, bad);
  bool ok = res.complete() && bad == 0;
  links(c);

  const auto nic = topo.find({1, 0, 0});
  const auto port = topo.find({0, 1, 0});
  if (!nic || topo[*nic].vendor != 0x8086 || !port) {
    print("pci: no e1000e at 01:00.0\n");
    return 1;
  }
  // Error reporting on every PCI Express function, so messages are sent and forwarded.
  unsigned reporting = 0, with_aer = 0;
  for (const auto& n : topo) {
    pci::device<cfg> d(c, n.addr);
    reporting += pci::enable_error_reporting(d);
    with_aer += d.find_ext_capability(pci::ext_cap::aer) != 0;
  }
  print("pci aer: reporting enabled on %u functions, %u with AER\n", reporting, with_aer);

  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  platform::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  waiter w{irq};
  ok &= nic_interrupts(c, *nic, w);
#ifdef VTR_PCI_AER
  ok &= aer(c, {0, 6, 0}, {8, 0, 0});
#endif
  ok &= reset_and_restore(c, *port, *nic);
  const auto dma = platform::pci_dma();
  print("pci dma: %s\n", dma ? "identity, coherent (no IOMMU)" : "none offered");
  ok &= dma.has_value();
  print(ok ? "pci demo ok\n" : "pci demo FAILED\n");
  return ok ? 0 : 1;
}
