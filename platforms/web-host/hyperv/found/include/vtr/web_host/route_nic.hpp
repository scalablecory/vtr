// The NIC `web::run` serves a route table on, found at boot (decision 0208), in place of the
// UEFI host's own file of this name.
#pragma once

#include <vtr/web_host/found_nic.hpp>

namespace vtr::web::uefi_host {
using route_nic = found_nic;
} // namespace vtr::web::uefi_host
