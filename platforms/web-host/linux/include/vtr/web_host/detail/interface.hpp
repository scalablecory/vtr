// The Linux host's view of the network interface its mDNS part answers on
// (host_mdns.hpp, decision 0108 item 30): which interface the default route leaves by
// (/proc/net/route), its index, IFF_RUNNING and first IPv4 address with its mask
// (getifaddrs(3)), its usable IPv6 addresses with their prefixes (/proc/net/if_inet6: not
// tentative, not failed DAD), the mDNS group memberships of a socket moved between
// interfaces by index, and the rtnetlink socket whose messages say when to read them again.
// Each read is a few system calls; the part reads at start and after each rtnetlink message,
// never on a timer.
#pragma once

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ifaddrs.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <netinet/in.h>
#include <span>
#include <sys/socket.h>
#include <unistd.h>
#include <vtr/io/address.hpp>
#include <vtr/mdns/responder.hpp>

namespace vtr::web::linux_host::detail {

// What the mDNS part caches of its interface (read_interface).
struct interface_state {
  unsigned index = 0;                 // 0: no such interface
  bool running = false;               // IFF_RUNNING: up with a carrier
  io::ipv4_address address{}, mask{}; // its first IPv4 address (any: none)
  std::array<io::ipv6_address, vtr::mdns::max_ipv6_addresses> addresses6{}; // usable ones
  std::array<std::uint8_t, vtr::mdns::max_ipv6_addresses> prefixes6{};      // their lengths
  std::size_t count6 = 0;                                                   // how many
  bool operator==(const interface_state&) const = default;
};

// The interface of the first default IPv4 route (destination and mask 0, up) in
// /proc/net/route into `out`, NUL-terminated: false when there is none or the file cannot
// be read.
inline bool default_route_interface(std::span<char, IF_NAMESIZE> out) noexcept {
  std::FILE* routes = std::fopen("/proc/net/route", "re");
  if (routes == nullptr)
    return false;
  char line[256];
  bool found = false;
  // The first line is the column names; each route is "Iface Destination Gateway Flags
  // RefCnt Use Metric Mask ...", the addresses in hexadecimal.
  while (!found && std::fgets(line, sizeof line, routes) != nullptr) {
    char name[IF_NAMESIZE]{};
    unsigned destination = 0, gateway = 0, flags = 0, mask = 0;
    if (std::sscanf(line, "%15s %x %x %x %*d %*d %*d %x", name, &destination, &gateway, &flags,
                    &mask) == 5 &&
        destination == 0 && mask == 0 && (flags & 1u) != 0) { // RTF_UP
      std::memcpy(out.data(), name, sizeof name);
      found = true;
    }
  }
  std::fclose(routes);
  return found;
}

// The usable IPv6 addresses of interface `index` from /proc/net/if_inet6 into `out`: those
// neither tentative (IFA_F_TENTATIVE) nor failed by DAD (IFA_F_DADFAILED), at most
// max_ipv6_addresses.
inline void read_addresses6(unsigned index, interface_state& out) noexcept {
  std::FILE* table = std::fopen("/proc/net/if_inet6", "re");
  if (table == nullptr)
    return;
  char line[128];
  // "<32 hex digits> <index> <prefix length> <scope> <flags> <name>", numbers in hex.
  while (out.count6 < out.addresses6.size() && std::fgets(line, sizeof line, table) != nullptr) {
    char hex[33]{};
    unsigned at = 0, prefix = 0, scope = 0, flags = 0;
    if (std::sscanf(line, "%32s %x %x %x %x", hex, &at, &prefix, &scope, &flags) != 5 ||
        at != index || (flags & (IFA_F_TENTATIVE | IFA_F_DADFAILED)) != 0 || prefix > 128)
      continue;
    io::ipv6_address& address = out.addresses6[out.count6];
    bool parsed = true;
    for (std::size_t i = 0; i < 16; ++i) {
      unsigned byte = 0;
      parsed = parsed && std::sscanf(hex + 2 * i, "%2x", &byte) == 1;
      address.bytes[i] = static_cast<std::uint8_t>(byte);
    }
    if (parsed)
      out.prefixes6[out.count6++] = static_cast<std::uint8_t>(prefix);
  }
  std::fclose(table);
}

// Interface `name`'s state now (index 0 when there is no such interface). The IPv6
// addresses only when `v6`.
inline interface_state read_interface(const char* name, bool v6) noexcept {
  interface_state state;
  state.index = ::if_nametoindex(name);
  if (state.index == 0)
    return state;
  ::ifaddrs* all = nullptr;
  if (::getifaddrs(&all) == 0) {
    for (const ::ifaddrs* entry = all; entry != nullptr; entry = entry->ifa_next) {
      if (std::strcmp(entry->ifa_name, name) != 0)
        continue;
      state.running = state.running || (entry->ifa_flags & IFF_RUNNING) != 0;
      if (entry->ifa_addr != nullptr && entry->ifa_addr->sa_family == AF_INET &&
          entry->ifa_netmask != nullptr && state.address.is_any()) {
        const auto* address = reinterpret_cast<const ::sockaddr_in*>(entry->ifa_addr);
        const auto* mask = reinterpret_cast<const ::sockaddr_in*>(entry->ifa_netmask);
        state.address = {ntohl(address->sin_addr.s_addr)};
        state.mask = {ntohl(mask->sin_addr.s_addr)};
      }
    }
    ::freeifaddrs(all);
  }
  if (v6)
    read_addresses6(state.index, state);
  return state;
}

// Moves socket `fd`'s mDNS group memberships from interface `from` to interface `to` (0:
// none) and its multicast sends to `to`: 224.0.0.251, and with `v6` (the socket is
// dual-stack) ff02::fb too. Leaving `from` may fail (the interface is gone) and is not
// reported. False when a join fails: errno says why.
inline bool move_groups(int fd, unsigned from, unsigned to, bool v6) noexcept {
  ::ip_mreqn group{};
  group.imr_multiaddr.s_addr = htonl(vtr::mdns::group.value);
  ::ipv6_mreq group6{};
  std::memcpy(&group6.ipv6mr_multiaddr, vtr::mdns::group6.bytes.data(), 16);
  if (from != 0) {
    group.imr_ifindex = static_cast<int>(from);
    (void)::setsockopt(fd, IPPROTO_IP, IP_DROP_MEMBERSHIP, &group, sizeof group);
    group6.ipv6mr_interface = from;
    if (v6)
      (void)::setsockopt(fd, IPPROTO_IPV6, IPV6_LEAVE_GROUP, &group6, sizeof group6);
  }
  if (to == 0)
    return true;
  group.imr_ifindex = static_cast<int>(to);
  group6.ipv6mr_interface = to;
  const int index = static_cast<int>(to);
  ::ip_mreqn sends{};
  sends.imr_ifindex = index;
  return ::setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &group, sizeof group) == 0 &&
         ::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &sends, sizeof sends) == 0 &&
         (!v6 || (::setsockopt(fd, IPPROTO_IPV6, IPV6_JOIN_GROUP, &group6, sizeof group6) == 0 &&
                  ::setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_IF, &index, sizeof index) == 0));
}

// Every datagram socket `fd` sends leaves with TTL (and with `v6`, hop limit) 255, unicast
// and multicast (RFC 6762 11). False when the kernel refuses: errno says why.
inline bool send_with_ttl_255(int fd, bool v6) noexcept {
  const int ttl = 255;
  return ::setsockopt(fd, IPPROTO_IP, IP_TTL, &ttl, sizeof ttl) == 0 &&
         ::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl) == 0 &&
         (!v6 || (::setsockopt(fd, IPPROTO_IPV6, IPV6_UNICAST_HOPS, &ttl, sizeof ttl) == 0 &&
                  ::setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, &ttl, sizeof ttl) == 0));
}

// Whether rtnetlink datagram `data` holds a link message (RTM_NEWLINK) for interface
// `index` saying it is not running. Each message is copied out before it is read, as the
// buffer need not be aligned.
inline bool link_went_down(std::span<const std::byte> data, unsigned index) noexcept {
  std::size_t at = 0;
  while (data.size() - at >= sizeof(::nlmsghdr)) {
    ::nlmsghdr header{};
    std::memcpy(&header, data.data() + at, sizeof header);
    if (header.nlmsg_len < sizeof header || header.nlmsg_len > data.size() - at)
      return false;
    if (header.nlmsg_type == RTM_NEWLINK && header.nlmsg_len >= NLMSG_LENGTH(sizeof(::ifinfomsg))) {
      ::ifinfomsg link{};
      std::memcpy(&link, data.data() + at + NLMSG_HDRLEN, sizeof link);
      if (static_cast<unsigned>(link.ifi_index) == index && (link.ifi_flags & IFF_RUNNING) == 0)
        return true;
    }
    at += NLMSG_ALIGN(header.nlmsg_len);
    if (at > data.size())
      return false;
  }
  return false;
}

// A NETLINK_ROUTE socket subscribed to link changes, IPv4 and IPv6 address changes and
// IPv4 route changes (rtnetlink(7)), blocking, so a ring's read waits on it; -1 with errno
// when it cannot be opened.
inline int open_route_events() noexcept {
  const int fd = ::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
  if (fd < 0)
    return -1;
  ::sockaddr_nl local{};
  local.nl_family = AF_NETLINK;
  local.nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR | RTMGRP_IPV4_ROUTE;
  if (::bind(fd, reinterpret_cast<const ::sockaddr*>(&local), sizeof local) != 0) {
    const int saved = errno;
    ::close(fd);
    errno = saved;
    return -1;
  }
  return fd;
}

} // namespace vtr::web::linux_host::detail
