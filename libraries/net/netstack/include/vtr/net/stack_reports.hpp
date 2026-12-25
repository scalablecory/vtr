// What the native stack reports to its callers as plain values (<vtr/net/stack.hpp>
// includes this): the last ICMP error a UDP socket saw, a router advertisement's flags, what
// happens to IPv6 addresses, and an echo reply.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/io/address.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// The last ICMP error a UDP socket received (RFC 1122 4.1.3.3).
struct udp_error {
  std::uint8_t type = 0, code = 0;
  io::ipv4_endpoint destination{}; // where the offending datagram went
  io::ipv4_address reporter{};
  std::uint16_t mtu = 0; // fragmentation needed: the path MTU to `destination` now
};

// An ICMP error about a datagram a udp6_socket sent: ICMPv6 (`icmp6`), or ICMPv4 for one it
// sent to a mapped address (the address then mapped). `mtu` is the path MTU to
// `destination` after a Packet Too Big (or fragmentation needed).
struct udp6_error {
  std::uint8_t type = 0, code = 0;
  bool icmp6 = true;
  io::ipv6_endpoint destination{};
  io::ipv6_address reporter{};
  std::uint16_t mtu = 0;
};

// The Managed and Other flags of the last router advertisement (`seen`: one came).
struct router_flags6 {
  bool seen = false, managed = false, other = false;
};

// Whom the stack tells of its IPv6 addresses and of routers' name servers
// (stack::set_ipv6_events). Both are called from the stack's input or timers: they wake who
// waits, and do not call the stack. Both are set.
struct ipv6_events {
  // An address became usable, was found to be another host's, or went.
  void (*addresses_changed)(void* ctx) noexcept = nullptr;
  // `router` told of `servers`, good for `seconds` from now (RFC 8106 5.1): 0 takes them back,
  // 0xffffffff is forever. With each advertisement that has any; the stack keeps none. The
  // span is good during the call.
  void (*name_servers)(void* ctx, const io::ipv6_address& router,
                       std::span<const io::ipv6_address> servers,
                       std::uint32_t seconds) noexcept = nullptr;
};

// The reply to an echo request (stack::ping).
struct echo_reply {
  io::ipv6_address source{}; // who answered (an IPv4 address mapped)
  std::uint16_t identifier = 0, sequence = 0;
  std::size_t size = 0;   // data bytes, now the lease's region
  bool truncated = false; // the reply carried more than the lease had room for
  time::duration rtt{};   // from the request's send to the reply's arrival
};

} // namespace vtr::net
