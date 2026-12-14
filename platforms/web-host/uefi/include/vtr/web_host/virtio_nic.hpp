// The UEFI web host's virtio-net NIC (<vtr/web_host/uefi.hpp>'s NIC parameter): the first
// virtio-net function on PCI (modern or transitional), its modern interface, MSI-X entry 0
// for receive and entry 1, when the device takes it, for configuration changes (link
// state), a 256-entry queue. Its start is src/virtio_nic.cpp, which only the images on
// this NIC compile (cmake/vtr-app.cmake, NIC virtio).
#pragma once

#include <vtr/virtio/net.hpp>
#include <vtr/virtio/pci_transport.hpp>
#include <vtr/web_host/uefi.hpp>

namespace vtr::web::uefi_host {

// virtio-net on PCI, for start and run_services.
struct virtio_nic {
  using device = virtio::net_device<virtio::pci_transport, platform::identity_dma>;
  // Finds, wires and initializes the device; prints "virtio-net <mac>, queue, features,
  // link" (<vtr/web_host/uefi.hpp>'s header comment).
  static started_nic<device> start(const nic_wiring& wiring) noexcept;
};

} // namespace vtr::web::uefi_host
