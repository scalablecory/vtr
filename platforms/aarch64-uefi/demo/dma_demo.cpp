// Decision 0039 on AArch64: the non-coherent DMA domain's cache maintenance runs (DC CVAC
// and DC CIVAC by line over a lease's range, DSB SY) and the data survives it; a domain
// whose window ends below the buffer refuses it; the PCIe host bridge's memory windows
// were read from the device tree. TCG models no caches, so this cannot show that the
// maintenance is needed or sufficient: that waits for non-coherent hardware (phase 15).
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/platform/platform.hpp>

namespace {
using namespace vtr;
alignas(64) std::byte storage[4096 + 64];
} // namespace

int vtr::platform::app_main() noexcept {
  using dir = machine::dma_direction;
  // A lease with its data starting mid-line and its tailroom ending mid-line, so the
  // first and last lines are partial.
  lease l = lease::borrow(std::span<std::byte>(storage).subspan(5, 4096 + 50));
  l.clear(3);
  for (std::uint32_t i = 0; i < 1000; ++i)
    l.append(1)[0] = std::byte{static_cast<unsigned char>(i * 7)};
  aarch64::noncoherent_dma d;
  bool ok = true;
  for (dir way : {dir::to_device, dir::from_device, dir::both}) {
    const auto a = d.map(l, way);
    ok = ok && a && a->value == reinterpret_cast<std::uintptr_t>(l.bytes().data());
    d.unmap(l, way);
  }
  for (std::uint32_t i = 0; i < 1000; ++i)
    ok = ok && l.bytes()[i] == std::byte{static_cast<unsigned char>(i * 7)};
  print("dma: maintenance over %u bytes, data %s\n",
        static_cast<unsigned>(machine::dma_range(l).size()), ok ? "intact" : "changed");
  // A 32-bit device below this RAM (QEMU virt's starts at 1 GiB): a window of 1 GiB.
  machine::linear_dma_domain<aarch64::identity_memory> low{
      {phys_addr{0}, dma_addr{0}, std::uint64_t{1} << 30}};
  // A buffer in the started cores' stack window is not identity mapped (M3A-9): refused.
  lease win = lease::borrow(
      {reinterpret_cast<std::byte*>(aarch64::stack_window + 2 * 4096 + 64), std::size_t{128}});
  win.commit(128);
  aarch64::identity_dma id;
  const bool refused =
      !low.map(l, dir::to_device).has_value() && !id.map(win, dir::to_device).has_value() &&
      !d.map(win, dir::to_device).has_value() && id.map(l, dir::to_device).has_value();
  const auto& bridge = platform::pci_bridge();
  print("dma: window refused %d; pci windows %u (ignored %u)\n", refused,
        static_cast<unsigned>(bridge.windows()), platform::info().pci_windows_ignored);
  // QEMU virt's two memory windows: 32-bit at 0x1000_0000 and 64-bit at 0x80_0000_0000,
  // both one to one.
  const bool windows = bridge.windows() == 2 &&
                       bridge.to_phys(bus_addr{0x1000'0000}, 0x1000) == phys_addr{0x1000'0000} &&
                       !bridge.to_phys(bus_addr{0x0fff'f000}, 0x1000).has_value();
  if (ok && refused && windows) {
    print("dma demo ok\n");
    return 0;
  }
  return 1;
}
