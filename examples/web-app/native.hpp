// The native-stack compositions' choices (Linux TAP, UEFI, the GEM kernel image, the
// Raspberry Pi images through rpi_app.hpp, and their simulated twins): the stack's table
// sizes and TCP buffers, in one place so they all build the same stack.
#pragma once

#include "app.hpp"

#include <vtr/net/host_adapters.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

// Connection slots: every HTTP connection and bulk session at once share the default 32
// (HTTP limits itself to max_http_connections; a connection over the table's capacity is
// refused by the stack). Reassembly: 4 datagrams, up to 9 KiB each (the largest mDNS
// message, RFC 6762 17).
// The TLS builds (VTR_WEB_APP_TLS) have 48: the connection budget's 32 over both listeners,
// and 16 more for the two accept backlogs (8 each) and the connections a flood opens past
// the budget while they are refused and closing (https.hpp). Entries no application holds
// do not fill the table against the other listener's reserve: closed connections whose peer
// stopped acknowledging are reset when it is full (decision 0064; review M4R-1, which found
// peers that vanish after the handshake holding all 48 in FIN-WAIT-1 for minutes), and so
// are those closed longer than native_orphan_drain_limit ago that still have data or a FIN
// unacknowledged (decision 0065; review M4RR-1: peers that read a few bytes at a time).
#ifdef VTR_WEB_APP_TLS
inline constexpr unsigned native_connections = 48;
#else
inline constexpr unsigned native_connections = 32;
#endif
inline constexpr vtr::net::stack_limits native_limits{.connections = native_connections,
                                                      .listeners = 4,
                                                      .udp_sockets = 4,
                                                      .arp_pending = 16,
                                                      .reassembly = 4,
                                                      .path_mtus = 8};
// The stack links what native_limits has entries for; its tables, sized by native_limits
// at construction, come from the system pages.
using native_stack = vtr::net::protocol_stack<vtr::net::protocols_of(native_limits)>;

// A receive buffer over 64 KiB, so connections advertise a window scale (RFC 7323) and the
// scaling code runs in every composition, not only in the unit tests.
inline constexpr std::uint32_t native_tcp_rx = 128 * 1024;
inline constexpr std::uint32_t native_tcp_tx = vtr::net::default_tcp_buffer;

// The connections' buffers, of those sizes, leased from the system pages as connections
// open and returned as they close (decision 0113 item 8). Must outlive the stack.
struct native_tcp_buffers {
  vtr::paged_buffer_pool<> rx{native_tcp_rx}, tx{native_tcp_tx};
  vtr::net::tcp_pools pools() noexcept { return {rx, tx}; }
};

// How long a connection the app has closed may take to deliver the rest of its response
// and its FIN before the app's ABORT may take its slot on a full table (decision 0065).
// A response on a LAN drains in milliseconds, and 2 s covers several retransmission
// timeouts; to keep the table full of closed connections that are younger, an attacker
// must make the server close 24 a second (48 / 2 s), each after a full TCP handshake.
// Without table pressure nothing is reset, however slow the reader.
inline constexpr vtr::time::duration native_orphan_drain_limit = vtr::time::seconds(2);

// The stack configuration every native composition shares: buffers and the drain limit.
inline void apply_native_config(vtr::net::stack_config& c) noexcept {
  c.tcp_rx_buffer = native_tcp_rx;
  c.tcp_tx_buffer = native_tcp_tx;
  c.tcp_orphan_drain_limit = native_orphan_drain_limit;
}

// The native compositions' DHCP host: applies the lease to the stack (as
// net::dhcp_host_adapter does), then calls the hook. The address changes only here (a
// lease bound or given up, including after the stack lost it to another host), so the
// composition reacts at once (the mDNS responder reads the address, the console reports
// it) instead of polling for it. An env that sets address_events wires this.
class notifying_dhcp_host : public vtr::net::dhcp_host_adapter {
public:
  using hook = void (*)(void* ctx) noexcept;
  explicit notifying_dhcp_host(vtr::net::stack& s) noexcept : dhcp_host_adapter(s) {}
  void on_change(hook f, void* ctx) noexcept {
    f_ = f;
    ctx_ = ctx;
  }
  template <class Lease>
  void bind(const Lease& l) noexcept {
    dhcp_host_adapter::bind(l);
    changed();
  }
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
    changed();
  }

private:
  void changed() const noexcept {
    if (f_)
      f_(ctx_);
  }
  hook f_ = nullptr;
  void* ctx_ = nullptr;
};
