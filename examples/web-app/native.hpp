// The native-stack compositions' choices (UEFI, Linux TAP, simulator): the stack's table
// sizes and TCP buffers, in one place so the three build the same stack.
#pragma once

#include "app.hpp"

#include <vtr/net/stack.hpp>

// Connection slots: every HTTP connection and bulk session at once share the default 32
// (HTTP limits itself to max_http_connections; a connection over the table's capacity is
// refused by the stack). Reassembly: 4 datagrams, up to 9 KiB each (the largest mDNS
// message, RFC 6762 17).
inline constexpr vtr::net::stack_limits native_limits{.connections = 32,
                                                      .listeners = 4,
                                                      .udp_sockets = 4,
                                                      .arp_pending = 16,
                                                      .reassembly = 4,
                                                      .path_mtus = 8};
using native_stack = vtr::net::sized_stack<native_limits>;

// A receive buffer over 64 KiB, so connections advertise a window scale (RFC 7323) and the
// scaling code runs in every composition, not only in the unit tests.
inline constexpr std::uint32_t native_tcp_rx = 128 * 1024;
inline constexpr std::uint32_t native_tcp_tx = vtr::net::default_tcp_buffer;
inline constexpr std::size_t native_tcp_memory =
    native_stack::tcp_memory_needed(native_tcp_rx, native_tcp_tx);

inline void apply_native_buffers(vtr::net::stack_config& c) noexcept {
  c.tcp_rx_buffer = native_tcp_rx;
  c.tcp_tx_buffer = native_tcp_tx;
}
