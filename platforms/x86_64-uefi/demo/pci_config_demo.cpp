// PCI configuration through ECAM (the MCFG's window) against the ports. On q35 (an MCFG):
// pci_config() uses ECAM, its window is mapped uncached, every function's first 256 bytes
// read the same both ways, the extended space (from 0x100) is reachable only through ECAM
// (the ports read all ones there instead of aliasing offset 0), and a write through one is
// seen through the other. On i440FX (`pc`, no MCFG; VTR_EXPECT_NO_MCFG): pci_config() falls
// back to the ports and still finds every function.
#include <vtr/platform/platform.hpp>

namespace {
struct counts {
  unsigned functions = 0, mismatches = 0;
};
} // namespace

int vtr::platform::app_main() noexcept {
  config_access cfg = platform::pci_config();
  port_config_access ports;
  counts c;
  pci::enumerate(cfg, [&](pci::device<config_access>& d) {
    ++c.functions;
    for (std::uint16_t off = 0; off < 256; off += 4) {
      const std::uint32_t mask = off == 4 ? 0xffffu : 0xffffffffu; // status bits are live
      if ((d.read32(off) & mask) != (ports.read32(d.addr(), off) & mask))
        ++c.mismatches;
    }
  });
  // The ports cannot reach past 255: all ones, not offset 0 again.
  const pci::address host{0, 0, 0};
  const bool ports_bounded = ports.read32(host, 0x100) == 0xffffffffu &&
                             ports.read32(host, 0x100) != ports.read32(host, 0);
  print("pci config demo: %u functions, %u mismatches, ecam 0x%llx buses %u-%u, ports bounded %d\n",
        c.functions, c.mismatches, static_cast<unsigned long long>(cfg.ecam), cfg.first_bus,
        cfg.last_bus, ports_bounded);
  bool ok = c.functions >= 2 && c.mismatches == 0 && ports_bounded;
#ifdef VTR_EXPECT_NO_MCFG
  ok = ok && cfg.ecam == 0;
#else
  // The window is mapped uncached, its first and last bus alike.
  const std::uint64_t lo = cfg.ecam + (std::uint64_t{cfg.first_bus} << 20);
  const std::uint64_t hi = cfg.ecam + (std::uint64_t{cfg.last_bus} << 20) + 0xff000;
  const bool uncached = platform::detail::page_uncached(lo) && platform::detail::page_uncached(hi);
  // The extended space: a PCI Express function's (q35 makes the virtio devices on its root
  // bus express ones; the host bridge is conventional, 256 bytes) first extended capability
  // header reads as a register (0 when the list is empty), not as a missing one.
  // The test machine adds a root port (express, with an AER capability) and a device
  // behind it on bus 1, which enumeration reaches through the bridge.
  std::uint32_t ext = 0xffffffffu;
  unsigned past_bus0 = 0;
  pci::enumerate(cfg, [&](pci::device<config_access>& d) {
    if (cfg.read32(d.addr(), 0x100) != 0xffffffffu) {
      ext = cfg.read32(d.addr(), 0x100);
      past_bus0 += d.addr().bus > 0 ? 1 : 0; // an express endpoint: only ECAM reaches this
    }
  });
  // A write through ECAM is seen through the ports and back: the interrupt line of the
  // first function with a header of type 0 (a scratch register, restored).
  bool write_seen = false;
  pci::enumerate(cfg, [&](pci::device<config_access>& d) {
    if (write_seen || (d.read8(0x0e) & 0x7f) != 0)
      return;
    const std::uint32_t was = d.read32(0x3c);
    d.write32(0x3c, (was & ~0xffu) | 0x5a);
    const bool via_ports = (ports.read32(d.addr(), 0x3c) & 0xff) == 0x5a;
    ports.write32(d.addr(), 0x3c, (was & ~0xffu) | 0xa5);
    write_seen = via_ports && (d.read32(0x3c) & 0xff) == 0xa5;
    d.write32(0x3c, was);
  });
  print("pci config demo: uncached %d, extended 0x%x, past bus 0 %u, write seen %d\n", uncached,
        ext, past_bus0, write_seen);
  ok = ok && cfg.ecam != 0 && cfg.first_bus == 0 && cfg.last_bus >= cfg.first_bus && uncached &&
       ext != 0xffffffffu && past_bus0 >= 1 && write_seen;
#endif
  print(ok ? "pci config demo ok\n" : "pci config demo FAILED\n");
  return ok ? 0 : 1;
}
