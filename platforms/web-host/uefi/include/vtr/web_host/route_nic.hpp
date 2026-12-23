// The NIC `web::run` serves a route table on: virtio-net. An image that finds its NIC at boot
// has another file of this name, whose directory comes before this one's on its include path
// (hyperv/found/include, decision 0208).
#pragma once

#include <vtr/web_host/virtio_nic.hpp>

namespace vtr::web::uefi_host {
using route_nic = virtio_nic;
} // namespace vtr::web::uefi_host
