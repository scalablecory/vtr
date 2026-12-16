// io_uring's TCP stream, listener, connect and stream source, and its UDP socket and socket
// source, in the form from before decision 0096 (every failure a value: io::legacy_stream,
// io::legacy_datagram_socket, vtr/io/legacy.hpp), for the callers not yet converted (until
// 13j's E9): http, http2, dns, mdns, ntp, quic and the compositions. A
// converted caller uses net.hpp's names.
#pragma once

#include <vtr/io/legacy.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/uring/net6.hpp>

namespace vtr::uring::legacy {

using tcp_stream = io::legacy_stream<uring::tcp_stream>;
using tcp_listener = io::legacy_listener<uring::tcp_listener>;
using tcp_stream_source = io::legacy_stream_source<uring::tcp_stream_source>;
using udp_socket = io::legacy_datagram_socket<uring::udp_socket>;
using udp_socket_source = io::legacy_socket_source<uring::udp_socket_source>;
// The IPv6 (dual-stack) ones of net6.hpp.
using tcp6_stream = io::legacy_stream<uring::tcp6_stream>;
using tcp6_listener = io::legacy_listener<uring::tcp6_listener>;
using udp6_socket = io::legacy_datagram_socket<uring::udp6_socket>;
using tcp6_stream_source = io::legacy_stream_source<uring::tcp6_stream_source>;
using udp6_socket_source = io::legacy_socket_source<uring::udp6_socket_source>;

// tcp_listener::listen returning the failure as its code.
inline io::result<tcp_listener> listen(ring& owner, io::ipv4_endpoint ep, int backlog = 128,
                                       const tcp_options& options = {}) {
  return io::legacy_open([&] { return uring::tcp_listener::listen(owner, ep, backlog, options); });
}
// tcp6_listener::listen returning the failure as its code.
inline io::result<tcp6_listener> listen(ring& owner, const io::ipv6_endpoint& ep, int backlog = 128,
                                        const tcp_options& options = {}) {
  return io::legacy_open([&] { return uring::tcp6_listener::listen(owner, ep, backlog, options); });
}

// uring::connect awaiting io::result<tcp_stream>, a refused or failed connect as its code.
inline auto connect(ring& owner, io::ipv4_endpoint to, io::cancel_token token = {},
                    tcp_options options = {}) {
  return io::legacy_connect(uring::connect(owner, to, token, options));
}
// The same to an IPv6 endpoint (a mapped one over IPv4).
inline auto connect(ring& owner, const io::ipv6_endpoint& to, io::cancel_token token = {},
                    tcp_options options = {}) {
  return io::legacy_connect(uring::connect(owner, to, token, options));
}

// udp_socket::bind returning the failure as its code.
inline io::result<udp_socket> bind(ring& owner, io::ipv4_endpoint ep,
                                   const udp_options& options = {}) {
  return io::legacy_open([&] { return uring::udp_socket::bind(owner, ep, options); });
}
// udp6_socket::bind returning the failure as its code.
inline io::result<udp6_socket> bind(ring& owner, const io::ipv6_endpoint& ep,
                                    const udp6_options& options = {}) {
  return io::legacy_open([&] { return uring::udp6_socket::bind(owner, ep, options); });
}

} // namespace vtr::uring::legacy
