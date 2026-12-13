// The board validation image (phase 13b): prints what a machine is, read from the CPU,
// the device tree, the devices and the firmware, so an emulated machine and a board can
// be compared line by line (results in design/hardware/). The same image runs on every
// machine the platform boots on; each section reports what is absent rather than failing.
#include <array>
#include <cstdint>
#include <string_view>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/cadence/gem.hpp>
#include <vtr/phy/phy.hpp>
#include <vtr/platform/platform.hpp>

using namespace vtr;
using namespace vtr::platform;

namespace {
using ull = unsigned long long;
using bus = regs::mmio_bus<>;

void cpu_registers() {
  print("cpu: MIDR_EL1 0x%llx MPIDR_EL1 0x%llx CurrentEL %u (entered at EL%u)\n",
        static_cast<ull>(VTR_AARCH64_MRS("midr_el1")),
        static_cast<ull>(VTR_AARCH64_MRS("mpidr_el1")), cpu::current_el(), info().entry_el);
  print("cpu: ID_AA64PFR0_EL1 0x%llx ID_AA64PFR1_EL1 0x%llx\n",
        static_cast<ull>(VTR_AARCH64_MRS("id_aa64pfr0_el1")),
        static_cast<ull>(VTR_AARCH64_MRS("id_aa64pfr1_el1")));
  print("cpu: ID_AA64ISAR0_EL1 0x%llx ID_AA64ISAR1_EL1 0x%llx\n",
        static_cast<ull>(VTR_AARCH64_MRS("id_aa64isar0_el1")),
        static_cast<ull>(VTR_AARCH64_MRS("id_aa64isar1_el1")));
  print("cpu: ID_AA64MMFR0_EL1 0x%llx ID_AA64MMFR1_EL1 0x%llx ID_AA64MMFR2_EL1 0x%llx\n",
        static_cast<ull>(VTR_AARCH64_MRS("id_aa64mmfr0_el1")),
        static_cast<ull>(VTR_AARCH64_MRS("id_aa64mmfr1_el1")),
        static_cast<ull>(VTR_AARCH64_MRS("id_aa64mmfr2_el1")));
  print("cpu: ID_AA64DFR0_EL1 0x%llx CTR_EL0 0x%llx\n",
        static_cast<ull>(VTR_AARCH64_MRS("id_aa64dfr0_el1")),
        static_cast<ull>(VTR_AARCH64_MRS("ctr_el0")));
  print("cpu: CNTFRQ_EL0 %llu Hz\n", static_cast<ull>(cpu::counter_hz()));
}

// The console's printf has no precision: a tree string goes through a NUL-terminated copy.
void show(const char* label, std::string_view s) {
  char buf[96];
  const std::size_t n = s.size() < sizeof buf - 1 ? s.size() : sizeof buf - 1;
  for (std::size_t i = 0; i < n; ++i)
    buf[i] = s[i];
  buf[n] = '\0';
  print("board: %s: %s\n", label, buf);
}

void description() {
  const auto& b = info().board;
  show("compatible", b.compatible);
  show("model", b.model);
  for (unsigned i = 0; i < b.memory_count; ++i)
    print("board: memory: 0x%llx, %llu MiB\n", static_cast<ull>(b.memory[i].base),
          static_cast<ull>(b.memory[i].size >> 20));
  print("board: cpus: %u\n", b.cpus);
  static const char* const consoles[] = {"none", "PL011", "BCM2835 mini UART", "Cadence UART"};
  print("board: console: %s at 0x%llx\n", consoles[static_cast<int>(b.console)],
        static_cast<ull>(b.console_base));
  if (b.intc == board::intc_kind::gicv2)
    print("board: interrupts: GICv2 (0x%llx, 0x%llx), v2m 0x%llx, timer INTID %u\n",
          static_cast<ull>(b.gicd), static_cast<ull>(b.gicc), static_cast<ull>(b.v2m), b.timer_ppi);
  else if (b.intc == board::intc_kind::bcm2836)
    print("board: interrupts: BCM2836 local (0x%llx) and BCM2835 (0x%llx)\n",
          static_cast<ull>(b.local_intc), static_cast<ull>(b.armctrl));
  print("board: psci: %s\n", b.psci ? (b.psci_hvc ? "hvc" : "smc") : "none");
  for (unsigned i = 0; i < b.cpus && i < 8; ++i)
    if (b.release[i])
      print("board: cpu %u spin-table release at 0x%llx\n", i, static_cast<ull>(b.release[i]));
}

// The PCIe host bridge (virt): every function of bus 0 by ECAM.
void pci_bus0() {
  const auto& t = tree();
  std::uint64_t ecam = 0, size = 0;
  t.each_compatible("pci-host-ecam-generic", [&](const devicetree::node& n) {
    if (const auto r = t.cpu_reg(n, 0)) {
      ecam = r->address;
      size = r->size;
    }
    return false;
  });
  if (!ecam) {
    print("pci: no PCIe host bridge in the tree\n");
    return;
  }
  const auto* cfg = static_cast<volatile std::uint32_t*>(map_mmio(phys_addr{ecam}, 1u << 20));
  if (!cfg || size < (1u << 20)) {
    print("pci: ECAM 0x%llx cannot be mapped\n", static_cast<ull>(ecam));
    return;
  }
  unsigned found = 0;
  for (unsigned dev = 0; dev < 32; ++dev) {
    const std::uint32_t id = cfg[(dev << 15) / 4];
    if ((id & 0xffff) == 0xffff)
      continue;
    const std::uint32_t cls = cfg[((dev << 15) + 8) / 4];
    print("pci: 00:%02x.0 %04x:%04x class %06x\n", dev, id & 0xffff, id >> 16, cls >> 8);
    ++found;
  }
  print("pci: ECAM 0x%llx, %u device(s) on bus 0\n", static_cast<ull>(ecam), found);
}

// The GEM's module ID and its PHY, found by scanning its MDIO port (clause 22): the PHY's
// address and ID registers, and the link it reports.
void gem_phy(std::uint64_t base) {
  const auto* r = static_cast<volatile std::uint32_t*>(map_mmio(phys_addr{base}, 0x1000));
  if (!r) {
    print("ethernet: the GEM at 0x%llx cannot be mapped\n", static_cast<ull>(base));
    return;
  }
  print("ethernet: Cadence GEM at 0x%llx, module 0x%08x\n", static_cast<ull>(base),
        r[cadence::gem_reg::modid::offset / 4]);
  cadence::gem_mdio<bus> mdio{bus(base)};
  mdio.enable();
  const auto a = phy::find_c22(mdio);
  if (!a) {
    print("ethernet: no PHY on the MDIO port\n");
    return;
  }
  phy::c22_phy p(mdio, *a);
  const auto id = p.identify();
  const auto s = p.status();
  if (!id || !s) {
    print("ethernet: PHY at %u does not answer\n", *a);
    return;
  }
  print("ethernet: PHY at %u, ID 0x%08x (OUI 0x%06x model 0x%02x rev %u), link %s", *a, id->raw,
        id->oui, id->model, id->revision, s->up ? "up" : "down");
  if (s->up)
    print(" %u Mb/s %s duplex", s->mbps, s->full_duplex ? "full" : "half");
  print("\n");
}

void controllers() {
  const auto& b = info().board;
  if (b.sdhci) {
    if (const auto* r = static_cast<volatile std::uint32_t*>(map_mmio(phys_addr{b.sdhci}, 0x100)))
      print("SD: SDHCI 0x%llx version 0x%x\n", static_cast<ull>(b.sdhci), r[0xfc / 4] >> 16);
  } else {
    print("SD: no SDHCI in the tree\n");
  }
  if (b.sdhost)
    print("SD: SDHOST at 0x%llx\n", static_cast<ull>(b.sdhost));
  if (b.usb) {
    if (const auto* r = static_cast<volatile std::uint32_t*>(map_mmio(phys_addr{b.usb}, 0x1000)))
      print("USB: DWC2 0x%llx id 0x%x\n", static_cast<ull>(b.usb), r[0x40 / 4]);
  } else {
    print("USB: no DWC2 in the tree\n");
  }
  if (b.gem)
    gem_phy(b.gem);
}

alignas(16) std::uint32_t property_words[64];

void firmware() {
  const auto& b = info().board;
  if (!b.mailbox) {
    print("firmware: no VideoCore mailbox in the tree\n");
    return;
  }
  if (!map_mmio(phys_addr{b.mailbox}, 0x40)) {
    print("firmware: the mailbox cannot be mapped\n");
    return;
  }
  bcm2835::firmware<bus, aarch64::noncoherent_memory> fw(bus(b.mailbox), property_words,
                                                         b.mailbox_dma_offset);
  if (const auto r = fw.board_revision())
    print("firmware: board revision 0x%06x\n", *r);
  else
    print("firmware: board revision unanswered\n");
  if (const auto r = fw.firmware_revision())
    print("firmware: revision 0x%08x\n", *r);
  if (const auto m = fw.arm_memory())
    print("firmware: ARM memory 0x%x+0x%x\n", m->base, m->size);
  if (const auto m = fw.vc_memory())
    print("firmware: VideoCore memory 0x%x+0x%x\n", m->base, m->size);
  if (const auto m = fw.mac_address())
    print("firmware: MAC %02x:%02x:%02x:%02x:%02x:%02x\n", (*m)[0], (*m)[1], (*m)[2], (*m)[3],
          (*m)[4], (*m)[5]);
  for (const std::uint32_t id : {bcm2835::clock_id::arm, bcm2835::clock_id::core,
                                 bcm2835::clock_id::uart, bcm2835::clock_id::emmc})
    if (const auto r = fw.clock_rate(id))
      print("firmware: clock %u: %u Hz\n", id, *r);
  if (const auto t = fw.temperature())
    print("firmware: temperature %u.%03u C\n", *t / 1000, *t % 1000);
}

void entropy_check() {
  std::array<std::byte, 32> buf{};
  entropy e;
  const bool ok = e.fill(buf);
  print("entropy: %s, %s\n", entropy_name(), ok ? "32 bytes" : "unavailable");
}
} // namespace

int vtr::platform::app_main() noexcept {
  cpu_registers();
  description();
  pci_bus0();
  controllers();
  firmware();
  entropy_check();
  print_boot_timing();
  print("validation ok\n");
  return 0;
}
