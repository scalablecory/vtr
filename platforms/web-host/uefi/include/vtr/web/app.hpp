// The UEFI web host: `web::run<Api>(state...)` as a bootable image on x86_64-uefi or
// aarch64-uefi, through the platforms' arch-neutral names (decision 0036). The machine it
// runs on, and the hook an image with more services than a route table uses instead, are
// <vtr/web_host/uefi.hpp>'s: entropy, the NIC (here virtio-net, virtio_nic), the native
// stack, DHCP and the console. `run` serves `Api` on port 80 as that machine's service set
// (route_services, <vtr/web_host/uefi_routes.hpp>, with its fetcher), and the console
// prints the ready line at the first lease. `run` returns only when the image cannot start
// (1); the image then halts. An application that also asks for HTTPS passes a `web::https`
// first, declared with that overload by <vtr/web/https.hpp> (decision 0103).
#pragma once

#include <type_traits>
#include <utility>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_routes.hpp>
#include <vtr/web_host/virtio_nic.hpp>

namespace vtr::web {

struct https; // <vtr/web/https.hpp>

// Serves `Api` over `state` on port 80 (see the header comment).
template <class Api, class... State>
  requires(!(std::is_same_v<std::remove_cvref_t<State>, https> || ...))
int run(State&&... state) {
  return uefi_host::run_services<uefi_host::route_services<Api, std::decay_t<State>...>,
                                 uefi_host::virtio_nic>(std::forward<State>(state)...);
}

} // namespace vtr::web
