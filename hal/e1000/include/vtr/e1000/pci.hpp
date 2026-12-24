// The controllers' PCI function: BAR0 (the registers, memory space) mapped, memory decoding
// and bus mastering enabled, and the MSI-X table (BAR3 on both) mapped and enabled. The
// driver then runs over regs::mmio_bus<>(registers()).
#pragma once

#include <cstdint>
#include <type_traits>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/pci.hpp>

namespace vtr::e1000 {

inline constexpr std::uint16_t pci_vendor_intel = 0x8086;
// The register window both chips decode (82574L: 128 KiB; 82576: 128 KiB).
inline constexpr std::uint64_t register_bytes = 128 * 1024;

class pci_function {
public:
  // `bridge` takes BAR ranges from bus to physical addresses (decision 0039); `map(phys,
  // size)` maps MMIO uncached (machine::mmio_mapper). False if BAR0 is absent, not memory,
  // smaller than register_bytes, outside the bridge's windows or refused by the mapper.
  // A device without a usable MSI-X table still probes (vectors() is 0: poll it).
  // One object may probe function after function: each probe forgets what the last one found,
  // and after a refused one registers() is null and vectors() 0. A driver that runs keeps the
  // registers it was given, so it is not disturbed.
  template <pci::config_access C, class Map>
    requires machine::mmio_mapper<std::remove_cvref_t<Map>>
  [[nodiscard]] bool probe(pci::device<C>& dev, const pci::host_bridge& bridge,
                           Map&& map) noexcept {
    regs_ = nullptr;
    table_ = nullptr;
    const pci::bar b0 = dev.read_bar(0);
    if (!b0.present() || !b0.memory || b0.size < register_bytes)
      return false;
    const auto phys = bridge.to_phys(b0.base, register_bytes);
    regs_ = phys ? map(*phys, register_bytes) : nullptr;
    if (regs_ == nullptr)
      return false;
    dev.set_command(pci::cmd::memory | pci::cmd::bus_master);
    if (dev.read_msix(msix_)) {
      const pci::bar tb = dev.read_bar(msix_.table_bar);
      const std::uint64_t bytes = std::uint64_t{msix_.table_size} * 16;
      if (tb.present() && tb.memory && std::uint64_t{msix_.table_offset} + bytes <= tb.size)
        if (const auto tp = bridge.to_phys(tb.base + msix_.table_offset, bytes))
          table_ = static_cast<volatile std::uint32_t*>(map(*tp, bytes));
      if (table_)
        dev.enable_msix(msix_, true);
    }
    return true;
  }

  [[nodiscard]] volatile void* registers() const noexcept { return regs_; }
  // MSI-X table entries (0 without a usable table).
  [[nodiscard]] unsigned vectors() const noexcept { return table_ ? msix_.table_size : 0; }
  // Programs and unmasks entry `entry`; false past the table. `m.address` is in the
  // device's view of memory.
  bool set_msix(unsigned entry, machine::msi_message m) noexcept {
    if (entry >= vectors())
      return false;
    pci::write_msix_entry(table_, entry, m.address.value, m.data);
    return true;
  }

private:
  volatile void* regs_ = nullptr;
  volatile std::uint32_t* table_ = nullptr;
  pci::msix_info msix_{};
};

} // namespace vtr::e1000
