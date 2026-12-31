// Flow steering for per-core stacks sharing one address (decisions 0029 and 0037): each
// core runs its own `net::stack` over its own receive/transmit pair of a multiqueue NIC,
// with the same MAC and addresses, and owns the connections it holds. The device (or the
// host behind it) puts a frame on some queue; `steer` says which core the frame belongs
// to, so a core that receives another's frame hands it over instead of answering it with
// a reset or a port unreachable.
//
// Ownership of a TCP or UDP flow, by our side (local address and port) and theirs:
//   - a local port in the ephemeral range (49152 to 65535, RFC 6335): port % cores. A
//     stack given `stack_config::flow_share` takes only ephemeral ports of its share, so
//     the replies to the flows it opens come back to it;
//   - any other local port (services, which every core listens on): a keyed hash of the
//     addresses, ports and protocol, % cores. The key comes from entropy and is the same
//     on every core; it keeps a peer from aiming every flow at one core.
// receive_spread.hpp has another rule, that of a card which spreads frames itself.
// Then by kind of frame:
//   - IPv4 and IPv6 TCP and UDP: the flow's owner.
//   - ICMP and ICMPv6 errors (unreachable, too big, time exceeded, parameter problem,
//     source quench, redirect): the owner of the flow in the datagram they quote (ours, so
//     its source is our side): path MTU and errors reach the connection they concern.
//   - Address resolution: ARP replies, gratuitous ARP and probes, Neighbor Advertisements,
//     Router Advertisements, Redirects and DAD Neighbor Solicitations go to every core
//     (each keeps its own neighbor cache and checks for conflicts); an ARP request or a
//     Neighbor Solicitation for our address is answered by the core it reached.
//   - Fragments (IPv4 MF or offset, an IPv6 fragment header that is not atomic): only the
//     first carries the ports, so every fragment goes to the core of the address pair's
//     hash, where the datagram is reassembled. A UDP service listens on every core, so it
//     gets the datagram; a socket only one core has (an ephemeral port) gets it only when
//     that is the core. Elsewhere it is lost, but not refused: a stack sends no port
//     unreachable for an ephemeral port of another core's share (stack_config::flow_share,
//     review P9D-4). A fixed port only one core holds (a client's, as DHCP's 68) gets only
//     the datagrams the hash gives that core, and the others answer port unreachable:
//     open such a port on every core, or use an ephemeral one. Fragmented TCP is dropped (counted):
//     delivered to a core that does not own the connection, it would be answered with a reset. TCP
//     peers do not fragment (path MTU discovery: Linux sets DF, IPv6 routers never fragment), and a
//     peer that did would stall as behind a firewall that drops fragments, not lose the connection.
//   - Anything else (ICMP echo, IGMP and MLD, other protocols and ethertypes, malformed
//     frames, which the stack then counts and drops): the core it reached.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/random/siphash.hpp>

namespace vtr::net {

struct flow_steering {
  random::key key;         // the same on every core; from entropy
  std::uint16_t cores = 1; // the number of stacks sharing the address
};

enum class steer_to : std::uint8_t {
  owner,      // the core in `steer_result::core` (which may be this one)
  every_core, // every core, this one included
  this_core,  // the core it reached
  drop,       // fragmented TCP: see above
};

struct steer_result {
  steer_to to = steer_to::this_core;
  std::uint16_t core = 0; // for steer_to::owner
};

inline constexpr std::uint16_t steering_ephemeral_min = 49152; // RFC 6335, as the stack's

namespace detail {
inline std::uint16_t steer_be16(const std::byte* p) noexcept {
  return static_cast<std::uint16_t>((std::to_integer<unsigned>(p[0]) << 8) |
                                    std::to_integer<unsigned>(p[1]));
}
inline std::uint64_t steer_be64(const std::byte* p) noexcept {
  std::uint64_t v = 0;
  for (int i = 0; i < 8; ++i)
    v = v << 8 | std::to_integer<unsigned>(p[i]);
  return v;
}
} // namespace detail

inline std::uint16_t steered_cores(const flow_steering& rule) noexcept { return rule.cores; }

// The owner of the flow between our side (`local`, `lport`) and theirs, both addresses
// `alen` bytes (4 or 16), `proto` 6 or 17.
inline std::uint16_t flow_owner(const flow_steering& s, const std::byte* local,
                                const std::byte* remote, std::size_t alen, std::uint16_t lport,
                                std::uint16_t rport, std::uint8_t proto) noexcept {
  if (s.cores <= 1)
    return 0;
  if (lport >= steering_ephemeral_min)
    return static_cast<std::uint16_t>(lport % s.cores);
  const std::uint64_t ports = std::uint64_t{lport} << 32 | std::uint64_t{rport} << 16 | proto;
  std::uint64_t h = 0;
  if (alen == 4) {
    std::uint32_t l = 0, r = 0;
    for (int i = 0; i < 4; ++i) {
      l = l << 8 | std::to_integer<unsigned>(local[i]);
      r = r << 8 | std::to_integer<unsigned>(remote[i]);
    }
    const std::uint64_t w[2] = {std::uint64_t{l} << 32 | r, ports};
    h = random::siphash24_words(s.key, w);
  } else {
    const std::uint64_t w[5] = {detail::steer_be64(local), detail::steer_be64(local + 8),
                                detail::steer_be64(remote), detail::steer_be64(remote + 8), ports};
    h = random::siphash24_words(s.key, w);
  }
  return static_cast<std::uint16_t>(h % s.cores);
}

// The core of a fragmented datagram: by its addresses alone (`alen` bytes each).
inline std::uint16_t fragment_owner(const flow_steering& s, const std::byte* src,
                                    const std::byte* dst, std::size_t alen) noexcept {
  if (s.cores <= 1)
    return 0;
  std::uint64_t w[4] = {};
  if (alen == 4) {
    w[0] = std::uint64_t{detail::steer_be16(src)} << 48 |
           std::uint64_t{detail::steer_be16(src + 2)} << 32 |
           std::uint64_t{detail::steer_be16(dst)} << 16 | detail::steer_be16(dst + 2);
  } else {
    w[0] = detail::steer_be64(src);
    w[1] = detail::steer_be64(src + 8);
    w[2] = detail::steer_be64(dst);
    w[3] = detail::steer_be64(dst + 8);
  }
  return static_cast<std::uint16_t>(random::siphash24_words(s.key, w) % s.cores);
}

namespace detail {
// TCP or UDP ports at `l4` (`avail` bytes there), with our side the destination when
// `inbound`, else the source (a quoted datagram we sent).
template <class Rule>
inline steer_result steer_ports(const Rule& s, const std::byte* src, const std::byte* dst,
                                std::size_t alen, const std::byte* l4, std::size_t avail,
                                std::uint8_t proto, bool inbound) noexcept {
  if (avail < 4)
    return {};
  const std::uint16_t sport = steer_be16(l4), dport = steer_be16(l4 + 2);
  if (inbound)
    return {steer_to::owner, flow_owner(s, dst, src, alen, dport, sport, proto)};
  return {steer_to::owner, flow_owner(s, src, dst, alen, sport, dport, proto)};
}

// An IPv4 datagram at `ip` (`n` bytes): `quoted` for the one inside an ICMP error.
template <class Rule>
inline steer_result steer_ipv4(const Rule& s, const std::byte* ip, std::size_t n,
                               bool quoted) noexcept {
  if (n < 20 || (std::to_integer<unsigned>(ip[0]) >> 4) != 4)
    return {};
  const std::size_t ihl = (std::to_integer<unsigned>(ip[0]) & 0xf) * 4u;
  if (ihl < 20 || n < ihl)
    return {};
  const auto proto = std::to_integer<std::uint8_t>(ip[9]);
  const std::byte* src = ip + 12;
  const std::byte* dst = ip + 16;
  if ((steer_be16(ip + 6) & 0x3fff) != 0) { // MF or an offset
    if (quoted)                             // ours: its first fragment carries the ports
      return (steer_be16(ip + 6) & 0x1fff) == 0
                 ? steer_ports(s, src, dst, 4, ip + ihl, n - ihl, proto, false)
                 : steer_result{};
    if (proto == 6)
      return {steer_to::drop, 0};
    return {steer_to::owner, fragment_owner(s, src, dst, 4)};
  }
  if (proto == 6 || proto == 17)
    return steer_ports(s, src, dst, 4, ip + ihl, n - ihl, proto, !quoted);
  if (proto == 1 && !quoted && n >= ihl + 8) {
    const unsigned type = std::to_integer<unsigned>(ip[ihl]);
    if (type == 3 || type == 4 || type == 5 || type == 11 || type == 12)
      return steer_ipv4(s, ip + ihl + 8, n - ihl - 8, true);
  }
  return {};
}

// An IPv6 datagram at `ip` (`n` bytes): `quoted` for the one inside an ICMPv6 error.
template <class Rule>
inline steer_result steer_ipv6(const Rule& s, const std::byte* ip, std::size_t n,
                               bool quoted) noexcept {
  if (n < 40 || (std::to_integer<unsigned>(ip[0]) >> 4) != 6)
    return {};
  const std::byte* src = ip + 8;
  const std::byte* dst = ip + 24;
  auto nh = std::to_integer<std::uint8_t>(ip[6]);
  std::size_t off = 40;
  // As many extension headers as the frame holds, as the stack's ip::v6::walk takes them
  // (review P9D-3): each is at least 8 bytes, so the frame bounds the walk.
  for (;;) {
    if (nh == 0 || nh == 43 || nh == 60) { // hop-by-hop, routing, destination options
      if (n < off + 8)
        return {};
      const std::size_t len = (std::to_integer<std::size_t>(ip[off + 1]) + 1) * 8;
      nh = std::to_integer<std::uint8_t>(ip[off]);
      off += len;
      continue;
    }
    if (nh == 51) { // authentication header
      if (n < off + 8)
        return {};
      const std::size_t len = (std::to_integer<std::size_t>(ip[off + 1]) + 2) * 4;
      nh = std::to_integer<std::uint8_t>(ip[off]);
      off += len;
      continue;
    }
    if (nh == 44) { // fragment
      if (n < off + 8)
        return {};
      const std::uint16_t fo = steer_be16(ip + off + 2);
      const auto inner = std::to_integer<std::uint8_t>(ip[off]);
      off += 8;
      nh = inner;
      if ((fo & 0xfff9) == 0) // offset 0 and M clear: an atomic fragment (RFC 6946)
        continue;
      if (quoted)
        return (fo & 0xfff8) == 0 && (nh == 6 || nh == 17)
                   ? steer_ports(s, src, dst, 16, ip + off, n - off, nh, false)
                   : steer_result{};
      if (nh == 6)
        return {steer_to::drop, 0};
      return {steer_to::owner, fragment_owner(s, src, dst, 16)};
    }
    break;
  }
  if (off > n)
    return {};
  if (nh == 6 || nh == 17)
    return steer_ports(s, src, dst, 16, ip + off, n - off, nh, !quoted);
  if (nh == 58 && !quoted && n >= off + 8) {
    const unsigned type = std::to_integer<unsigned>(ip[off]);
    if (type >= 1 && type <= 4) // unreachable, too big, time exceeded, parameter problem
      return steer_ipv6(s, ip + off + 8, n - off - 8, true);
    if (type == 134 || type == 136 || type == 137) // RA, NA, redirect
      return {steer_to::every_core, 0};
    if (type == 135) { // NS: DAD (an unspecified source) concerns every core
      bool unspecified = true;
      for (int i = 0; i < 16; ++i)
        unspecified = unspecified && src[i] == std::byte{0};
      return {unspecified ? steer_to::every_core : steer_to::this_core, 0};
    }
  }
  return {};
}
} // namespace detail

// Which core `frame` (an Ethernet frame as received) belongs to: see the top of the file.
// `Rule` is flow_steering, or another type with a steered_cores(), a flow_owner() and a
// fragment_owner() (receive_spread.hpp).
template <class Rule>
inline steer_result steer(const Rule& s, std::span<const std::byte> frame) noexcept {
  if (frame.size() < 14)
    return {};
  const std::byte* p = frame.data();
  const std::uint16_t type = detail::steer_be16(p + 12);
  if (type == 0x0806) { // ARP
    if (frame.size() < 14 + 28)
      return {};
    const std::byte* a = p + 14;
    const std::uint16_t op = detail::steer_be16(a + 6);
    bool gratuitous = true, probe = true;
    for (int i = 0; i < 4; ++i) {
      gratuitous = gratuitous && a[14 + i] == a[24 + i];
      probe = probe && a[14 + i] == std::byte{0};
    }
    if (op == 2 || (op == 1 && (gratuitous || probe)))
      return {steer_to::every_core, 0};
    return {};
  }
  if (steered_cores(s) <= 1)
    return {};
  if (type == 0x0800)
    return detail::steer_ipv4(s, p + 14, frame.size() - 14, false);
  if (type == 0x86dd)
    return detail::steer_ipv6(s, p + 14, frame.size() - 14, false);
  return {};
}

} // namespace vtr::net
