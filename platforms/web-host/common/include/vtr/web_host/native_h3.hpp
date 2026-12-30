// The UDP socket of web::h3 on the native stack (the UEFI host's and the simulated host's
// host_h3.hpp): the one socket that all HTTP/3 clients of the application share.
#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vtr/net/legacy.hpp>
#include <vtr/web_host/https_h3.hpp>

namespace vtr::web_host {

// `Dual`: IPv6 and IPv4 clients, with web::ipv6.
template <bool Dual>
using native_h3_socket =
    std::conditional_t<Dual, net::legacy::udp6_socket, net::legacy::udp_socket>;

// Bound at `port` of `stack`, or why not. It holds h3_datagrams_held bytes of the datagrams that
// come while the core works; a new socket holds eight datagrams, fewer than a few clients send at
// once. Without a page for the longer queue it serves with the eight, and stack_stats'
// udp_queue_drops counts what is lost.
template <bool Dual>
io::result<native_h3_socket<Dual>> bind_native_h3(net::stack& stack, std::uint16_t port) {
  auto bound = [&] {
    if constexpr (Dual)
      return net::legacy::udp6_bind(stack, port);
    else
      return net::legacy::udp_bind(stack, port);
  }();
  constexpr std::size_t frame = 2048; // of the hosts' receive pools
  if (bound)
    (void)bound->hold_datagrams(h3_datagrams_held / frame);
  return bound;
}

} // namespace vtr::web_host
