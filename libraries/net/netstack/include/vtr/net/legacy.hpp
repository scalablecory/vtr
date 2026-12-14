// The stack's TCP streams, listeners and connects, and its UDP sockets and socket sources,
// in the form from before decision 0096 (every failure a value: io::legacy_stream,
// io::legacy_datagram_socket, vtr/io/legacy.hpp), for the callers not yet converted (until
// 13j's E9): http, http2, tls-stream, dns, dhcp, dhcp6, mdns, ntp and the compositions. A
// converted caller uses stack.hpp's names.
#pragma once

#include <cstdint>
#include <vtr/io/legacy.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/stack.hpp>

namespace vtr::net::legacy {

using tcp_stream = io::legacy_stream<net::tcp_stream>;
using tcp6_stream = io::legacy_stream<net::tcp6_stream>;
using tcp_listener = io::legacy_listener<net::tcp_listener>;
using tcp6_listener = io::legacy_listener<net::tcp6_listener>;
using tcp_stream_source = io::legacy_stream_source<net::tcp_stream_source>;
using tcp6_stream_source = io::legacy_stream_source<net::tcp6_stream_source>;
using udp_socket = io::legacy_datagram_socket<net::udp_socket>;
using udp6_socket = io::legacy_datagram_socket<net::udp6_socket>;
using udp_socket_source = io::legacy_socket_source<net::udp_socket_source>;
using udp6_socket_source = io::legacy_socket_source<net::udp6_socket_source>;

// stack::udp_bind, udp6_bind and udp_connect returning the failure as its code.
inline io::result<udp_socket> udp_bind(stack& net, std::uint16_t port) {
  return io::legacy_open([&] { return net.udp_bind(port); });
}
inline io::result<udp6_socket> udp6_bind(stack& net, std::uint16_t port) {
  return io::legacy_open([&] { return net.udp6_bind(port); });
}
inline io::result<udp_socket> udp_connect(stack& net, io::ipv4_endpoint peer,
                                          std::uint16_t port = 0) {
  return io::legacy_open([&] { return net.udp_connect(peer, port); });
}

// stack::tcp_listen and tcp6_listen returning the failure as its code.
inline io::result<tcp_listener> tcp_listen(stack& net, std::uint16_t port) {
  return io::legacy_open([&] { return net.tcp_listen(port); });
}
inline io::result<tcp6_listener> tcp6_listen(stack& net, std::uint16_t port) {
  return io::legacy_open([&] { return net.tcp6_listen(port); });
}

// stack::tcp_connect and tcp6_connect awaiting io::result<legacy stream>. `net` outlives
// the operation.
inline auto tcp_connect(stack& net, io::ipv4_endpoint to, io::cancel_token token = {}) {
  return io::make_legacy_op([&] { return net.tcp_connect(to, token); });
}
inline auto tcp6_connect(stack& net, io::ipv6_endpoint to, io::cancel_token token = {}) {
  return io::make_legacy_op([&] { return net.tcp6_connect(to, token); });
}

} // namespace vtr::net::legacy
