// The UEFI web host's virtio-net bring-up (include/vtr/web_host/virtio_nic.hpp).
#include <vtr/web_host/virtio_nic.hpp>

#include <vtr/allocators/pages.hpp>

namespace vtr::web::uefi_host {
namespace {

struct found_device {
  bool found = false;
  pci::address addr{};
};

long long ms(time::instant t) { return static_cast<long long>(t.ns / 1'000'000); }

} // namespace

started_nic<virtio_nic::device> virtio_nic::start(const nic_wiring& wiring) noexcept {
  platform::config_access cfg = platform::pci_config();
  found_device nicdev;
  pci::enumerate(cfg, [&](pci::device<platform::config_access>& d) {
    if (!nicdev.found && d.vendor() == virtio::pci_vendor &&
        (d.device_id() == virtio::pci_device_net_modern ||
         d.device_id() == virtio::pci_device_net_transitional))
      nicdev = {true, d.addr()};
  });
  if (!nicdev.found) {
    platform::print("no virtio-net device\n");
    return {};
  }
  // The transport keeps the device and the configuration access: both live as the image.
  static platform::config_access config = cfg;
  static pci::device<platform::config_access> pdev(config, nicdev.addr);
  static virtio::pci_transport transport;
  if (!transport.probe(pdev, platform::pci_bridge(), platform::mmio{})) {
    platform::print("virtio-net: no modern interface\n");
    return {};
  }
  if (!transport.set_msix(0, wiring.lines.message_for(nic_line))) {
    platform::print("virtio-net: no MSI-X\n");
    return {};
  }
  // The device keeps its memory and DMA mapper: they live as the image. Pages, not a whole
  // chunk of platform::memory() (decision 0113).
  static auto dma_mem = alloc::pages_provider::allocate(device::memory_needed(256), 4096);
  if (!dma_mem)
    return {};
  static platform::identity_dma dma;
  static device nic;
  virtio::net_config nc;
  nc.rx_vector = 0;
  const bool link_irq = transport.set_msix(1, wiring.lines.message_for(link_line));
  if (link_irq)
    nc.config_vector = 1;
  if (auto r = nic.init(transport, dma, *dma_mem, wiring.rx_pool, nc); !r) {
    platform::print("virtio-net: init failed (%d)\n", static_cast<int>(r.error()));
    return {};
  }
  const auto mac = nic.mac();
  platform::print("virtio-net %02x:%02x:%02x:%02x:%02x:%02x, queue %u, features %llx, link %s, "
                  "at %lld ms since power-on\n",
                  mac.bytes[0], mac.bytes[1], mac.bytes[2], mac.bytes[3], mac.bytes[4],
                  mac.bytes[5], nic.queue_size(), static_cast<unsigned long long>(nic.features()),
                  nic.link_up() ? "up" : "down", ms(wiring.clock.now()));
  return {&nic, link_irq};
}

} // namespace vtr::web::uefi_host
