// The UEFI host's `web::run<Api>(web::https{...}, state...)` (decision 0103), which
// <vtr/web/https.hpp> includes: the table on port 80 and on HTTPS, as the machine's service
// set (uefi_https.hpp's https_route_services), on virtio-net. Returns only when the image
// cannot start (1).
#pragma once

#include <type_traits>
#include <utility>
#include <vtr/web/app.hpp>
#include <vtr/web_host/uefi_https.hpp>

namespace vtr::web {

// Serves `Api` over `state` on port 80 and on `secure.port` (see the header comment).
// `secure.credentials` must live as the image.
template <class Api, class... State>
int run(const https& secure, State&&... state) {
  return uefi_host::run_services<uefi_host::https_route_services<Api, std::decay_t<State>...>,
                                 uefi_host::virtio_nic>(secure, std::forward<State>(state)...);
}

} // namespace vtr::web
