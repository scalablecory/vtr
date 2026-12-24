// PCI Express on the kernel platform (decision 0090): the tree's ECAM host bridge, read
// once on first use; ECAM mapped; its windows as resources for pci::assign; INTx through
// its interrupt-map to the GIC; the DMA domain its functions share. Its own object file:
// an image that never asks for PCI links none of it (kernel_pci_footprint).
#include <atomic>
#include <vtr/platform/platform.hpp>

namespace vtr::platform {
namespace {
constinit std::optional<board::pci_host> host;
constinit std::atomic<bool> described{false}, ecam_mapped{false};

void first_use() noexcept {
  if (described.load(std::memory_order_acquire))
    return;
  // Read and mapped by the boot core before other cores start: both change shared state
  // (the page tables) without a lock.
  if (this_core() != 0)
    panic("pci: the first use is the boot core's, before start_cores");
  host = board::find_pci_host(tree());
  described.store(true, std::memory_order_release);
}
} // namespace

const std::optional<board::pci_host>& pci_host() noexcept {
  first_use();
  return host;
}

pci::ecam_access pci_config() noexcept {
  first_use();
  if (!host)
    return {};
  if (!ecam_mapped.load(std::memory_order_acquire)) {
    if (this_core() != 0)
      panic("pci_config: the first call is the boot core's, before start_cores");
    if (!map_mmio(phys_addr{host->ecam}, host->ecam_size))
      return {};
    ecam_mapped.store(true, std::memory_order_release);
  }
  return {reinterpret_cast<volatile std::uint32_t*>(host->ecam),
          static_cast<unsigned>(host->last_bus) + 1};
}

const pci::host_bridge& pci_bridge() noexcept {
  static constexpr pci::host_bridge none{};
  first_use();
  return host ? host->bridge : none;
}

pci::resources pci_resources() noexcept {
  first_use();
  if (!host)
    return {};
  return pci::resources_of(host->bridge, host->first_bus, host->last_bus);
}

bool pci_bind_intx(interrupt_source& sink, const pci::intx_route& r, unsigned line) noexcept {
  first_use();
  if (!host || r.pin < 1 || r.pin > 4)
    return false;
  const auto unit = board::pci_unit(r.root);
  const std::uint32_t pin[1] = {r.pin};
  const auto s = tree().map_interrupt(host->node, unit, pin);
  return s && bind_irq(sink, *s, line);
}

std::optional<identity_dma> pci_dma() noexcept {
  first_use();
  if (!host || !host->coherent || host->iommu || !host->dma_identity)
    return std::nullopt;
  return identity_dma{};
}

} // namespace vtr::platform
