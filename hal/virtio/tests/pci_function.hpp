// A virtio PCI function for the transport's tests: a configuration space with a 16 KiB
// memory BAR 0 (sized as a device does), vendor and MSI-X capabilities written by the
// test, and a mapper that records what the driver maps and hands out host memory for BAR 0.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/core/address.hpp>
#include <vtr/pci/pci.hpp>

namespace vtr::virtio::testing::pci_fn {

// One PCI function with BAR 0 at `bar_base`.
inline constexpr std::uint64_t bar_base = 0x10000;
struct one_function {
  std::uint32_t cfg[64]{};
  bool wide_bar4 = false; // it has a 64-bit BAR 4 too, whose upper half is slot 5
  // Past the 256 bytes: all ones, and writes are ignored, as port_config_access does it.
  std::uint32_t read32(pci::address, std::uint16_t off) { return off < 256 ? cfg[off / 4] : ~0u; }
  void write32(pci::address, std::uint16_t off, std::uint32_t v) {
    if (wide_bar4 && off == 0x20)
      cfg[8] = (v & ~(0x4000u - 1)) | 0xcu; // 64 bits, prefetchable
    if (wide_bar4 && off == 0x24)
      cfg[9] = v;
    if (off >= 256 || (off >= 0x14 && off < 0x28)) // nor has it another BAR
      return;
    if (off == 0x04) // the status half is read-only here (no error bits to clear)
      v = (v & 0xffffu) | (cfg[1] & 0xffff0000u);
    cfg[off / 4] = off == 0x10 && v == ~0u ? ~(0x4000u - 1) : v;
  }
  void put(std::uint16_t off, const void* p, std::size_t n) {
    std::memcpy(reinterpret_cast<std::byte*>(cfg) + off, p, n);
  }
  // A virtio vendor capability (VIRTIO 1.2 4.1.4) at `at`, linked to `next`.
  void virtio_cap(std::uint8_t at, std::uint8_t next, std::uint8_t type, std::uint8_t bar,
                  std::uint32_t offset, std::uint32_t length, std::uint32_t extra = 0) {
    const std::uint8_t head[8] = {pci::cap::vendor, next, 20, type, bar, 0, 0, 0};
    put(at, head, 8);
    put(static_cast<std::uint16_t>(at + 8), &offset, 4);
    put(static_cast<std::uint16_t>(at + 12), &length, 4);
    put(static_cast<std::uint16_t>(at + 16), &extra, 4);
  }
};

// A function with every structure the driver uses, then MSI-X.
inline void minimal_function(one_function& fn) {
  fn.cfg[0] = 0x10411af4;
  fn.cfg[1] = (1u << 20) | 0x0002;
  fn.cfg[4] = bar_base;
  fn.cfg[0x34 / 4] = 0x40;
  fn.virtio_cap(0x40, 0x54, 1, 0, 0x0000, 0x100);
  fn.virtio_cap(0x54, 0x68, 2, 0, 0x1000, 0x100, 4);
  fn.virtio_cap(0x68, 0x7c, 3, 0, 0x2000, 0x10);
  fn.virtio_cap(0x7c, 0xcc, 4, 0, 0x2100, 0x100);
  fn.cfg[0xcc / 4] = (3u << 16) | 0x11; // MSI-X: four entries, table at 0x2800
  fn.cfg[0xd0 / 4] = 0x2800;
  fn.cfg[0xd4 / 4] = 0x2c00;
}

// What the driver mapped, in bus addresses (a test clears it first).
struct mapping {
  std::uint64_t phys, size;
};
alignas(4096) inline std::byte bar0[0x4000];
inline std::vector<mapping> mappings;
// Where the CPU sees BAR 0: at its bus address, unless a test's bridge moves it.
inline std::uint64_t bar_phys = bar_base;
inline void* map_bar0(vtr::phys_addr phys, std::uint64_t size) {
  mappings.push_back({phys.value - bar_phys + bar_base, size});
  return bar0 + (phys.value - bar_phys);
}
inline constexpr pci::host_bridge pc_bridge = pci::host_bridge::identity();
inline bool mapped_at(std::uint64_t off) {
  for (const auto& m : mappings)
    if (m.phys == bar_base + off)
      return true;
  return false;
}
inline std::uint64_t mapped_size(std::uint64_t off) {
  for (const auto& m : mappings)
    if (m.phys == bar_base + off)
      return m.size;
  return 0;
}

} // namespace vtr::virtio::testing::pci_fn
