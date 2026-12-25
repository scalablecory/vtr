// The UEFI web host: `web::run<Api>(state...)` as a bootable image on x86_64-uefi or
// aarch64-uefi, through the platforms' arch-neutral names (decision 0036). The machine it
// runs on, and the hook an image with more services than a route table uses instead, are
// <vtr/web_host/uefi.hpp>'s: entropy, the NIC (route_nic: virtio-net), the native
// stack, DHCP and the console. `run` serves `Api` on port 80 as that machine's service set
// (option_services over route_app, <vtr/web_host/uefi_services.hpp>, with its fetcher),
// and the console prints the ready line at the first lease. `run` returns only when the
// image cannot start (1); the image then halts. Host options (decision 0104,
// <vtr/web_host/options.hpp>) may be passed among the state, in any order: web::https
// (<vtr/web/https.hpp>), web::mdns (<vtr/web/mdns.hpp>, which then prints the ready line
// once the name is announced), web::test_services (<vtr/web/test_services.hpp>) and
// web::connection_limit (<vtr/web_host/options.hpp>: the connections served at once, and so
// the stack's connection table; the image reads no start-up options, so the application's
// run call is where an image sets it). At boot the image prints its connection and
// request-head limits and the memory they imply at worst (uefi_host::print_limits).
#pragma once

#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/web/errors.hpp>
#include <vtr/web_host/image_symbols.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/route_nic.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_routes.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web {

// The error page an application opts into by passing one among its state (errors.hpp,
// decision 0105). Its trace and types are named from the image's embedded name table,
// which passing it puts in the image (web_host::image_symbols, decision 0107 item 10).
using error_page = basic_error_page<web_host::image_symbols>;
// The same page for an image that is to hold none of its source's text (errors.hpp).
using error_page_without_source = basic_error_page_without_source<web_host::image_symbols>;

// Serves `Api` over the state among `args`, with the host options among them (see the header
// comment).
template <class Api, class... Args>
int run(Args&&... args) {
  return web_host::split_options(
      []<class... Options, class... State>(std::tuple<const Options&...> options,
                                           State&&... state) {
        using app_type =
            uefi_host::route_app<Api, web_host::has_option<web::ipv6, Options...>,
                                 web_host::clock_for<Options...>, web_host::view_for<Options...>,
                                 std::decay_t<State>...>;
        using set = uefi_host::option_services<app_type, uefi_host::route_nic, Options...>;
        return uefi_host::run_services<set, uefi_host::route_nic>(options,
                                                                  std::forward<State>(state)...);
      },
      std::forward<Args>(args)...);
}

} // namespace vtr::web
