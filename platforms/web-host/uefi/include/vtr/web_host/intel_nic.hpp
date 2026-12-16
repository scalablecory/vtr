// The UEFI web host's Intel NICs on QEMU q35 (<vtr/web_host/uefi.hpp>'s NIC parameter,
// x86-64; decision 0060): `e1000e_nic`, the 82574L (QEMU's e1000e), and `igb_nic`, the
// 82576 (QEMU's igb), over hal/e1000. Each finds the first function with its device ID on
// PCI, maps BAR0, takes MSI-X entry 0 for receive and entry 1, when the function has it,
// for link-state changes, and runs 256-descriptor rings. Only the chosen chip's code is
// instantiated, so an image holds its own driver alone (the footprint gates check it).
#pragma once

#include <cstdint>
#include <vtr/allocators/pages.hpp>
#include <vtr/e1000/e1000e.hpp>
#include <vtr/e1000/igb.hpp>
#include <vtr/e1000/pci.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/web_host/uefi.hpp>

namespace vtr::web::uefi_host {

namespace detail {
// The bring-up both Intel NICs share: `Nic` names its chip's device type, PCI device ID and
// console name (e1000e_nic, igb_nic).
template <class Nic>
started_nic<typename Nic::device> start_intel(const nic_wiring& wiring) noexcept {
  using device = typename Nic::device;
  platform::config_access cfg = platform::pci_config();
  bool found = false;
  pci::address addr{};
  pci::enumerate(cfg, [&](pci::device<platform::config_access>& d) {
    if (!found && d.vendor() == e1000::pci_vendor_intel && d.device_id() == Nic::pci_device) {
      found = true;
      addr = d.addr();
    }
  });
  if (!found) {
    platform::print("no %s device\n", Nic::name);
    return {};
  }
  // The function's BAR0 mapping lives as the image (the device's registers).
  static platform::config_access config = cfg;
  static pci::device<platform::config_access> pdev(config, addr);
  static e1000::pci_function fn;
  if (!fn.probe(pdev, platform::pci_bridge(), platform::mmio{})) {
    platform::print("%s: BAR0 not usable\n", Nic::name);
    return {};
  }
  if (!fn.set_msix(0, wiring.lines.message_for(nic_line))) {
    platform::print("%s: no MSI-X\n", Nic::name);
    return {};
  }
  constexpr std::uint16_t ring = 256;
  // The device keeps its memory and DMA mapper: they live as the image. Pages, not a whole
  // chunk of platform::memory() (decision 0113).
  static auto dma_mem = alloc::pages_provider::allocate(device::memory_needed(ring, ring), 4096);
  if (!dma_mem)
    return {};
  static platform::identity_dma dma;
  static device nic;
  e1000::nic_config nc;
  nc.rx_ring = ring;
  nc.tx_ring = ring;
  nc.rx_vector = 0;
  const bool link_irq = fn.set_msix(1, wiring.lines.message_for(link_line));
  if (link_irq)
    nc.link_vector = 1;
  if (auto r = nic.init(regs::mmio_bus<>(fn.registers()), dma, *dma_mem, wiring.rx_pool, nc); !r) {
    platform::print("%s: init failed (%d)\n", Nic::name, static_cast<int>(r.error()));
    return {};
  }
  const auto mac = nic.mac();
  platform::print("%s %02x:%02x:%02x:%02x:%02x:%02x, rings %u/%u, link %s, at %lld ms since "
                  "power-on\n",
                  Nic::name, mac.bytes[0], mac.bytes[1], mac.bytes[2], mac.bytes[3], mac.bytes[4],
                  mac.bytes[5], nic.rx_ring_size(), nic.tx_ring_size(),
                  nic.link_up() ? "up" : "down",
                  static_cast<long long>(wiring.clock.now().ns / 1'000'000));
  return {&nic, link_irq};
}
} // namespace detail

// The 82574L, for start and run_services.
struct e1000e_nic {
  using device = e1000::e1000e_device<regs::mmio_bus<>, platform::identity_dma>;
  static constexpr std::uint16_t pci_device = e1000::device_82574l;
  static constexpr const char* name = "e1000e"; // the console's and the counters' name
  static started_nic<device> start(const nic_wiring& wiring) noexcept {
    return detail::start_intel<e1000e_nic>(wiring);
  }
};

// The 82576, for start and run_services.
struct igb_nic {
  using device = e1000::igb_device<regs::mmio_bus<>, platform::identity_dma>;
  static constexpr std::uint16_t pci_device = e1000::device_82576;
  static constexpr const char* name = "igb"; // the console's and the counters' name
  static started_nic<device> start(const nic_wiring& wiring) noexcept {
    return detail::start_intel<igb_nic>(wiring);
  }
};

} // namespace vtr::web::uefi_host
