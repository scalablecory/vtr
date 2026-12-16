// The IPv6 host option, `web::ipv6` (options.hpp, decision 0108 item 29), which
// <vtr/web/ipv6.hpp> declares for an application and each host's part for it includes.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/io/address.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web {

// An application's request for IPv6 beside IPv4 (a dual stack). On a host with the native
// stack (the UEFI images, the twin): the stack's IPv6 (its link-local address, router
// discovery, SLAAC for each autonomous prefix, RFC 4862), DHCPv6 (RFC 8415) in the mode the
// router advertisements ask (Managed: an address; Other: the DNS servers only), every
// listener (HTTP, HTTPS) taking both families, the NTP pool's name resolved AAAA then A
// and polled over either family, and with web::mdns the AAAA records of the usable
// addresses. On the Linux host, whose OS owns the addresses: every listener one dual-stack
// io_uring socket (IPv4 clients seen mapped); its NTP and fetches stay on IPv4.
struct ipv6 {
  // Interface addresses the stack keeps (the link-local one, one per autonomous prefix,
  // DHCPv6's), and DHCPv6's UDP socket on port 546.
  static constexpr unsigned addresses = 4;
  static constexpr web_host::option_needs needs{.udp_sockets = 1, .ipv6_addresses = addresses};
};

} // namespace vtr::web

namespace vtr::web_host {

// The interface's usable IPv6 addresses and DHCPv6's DNS servers, as a host's IPv6 watch
// last read them (native_ipv6.hpp; sorted, so two reads of the same sets compare equal):
// what the other parts read (the NTP part's DNS servers, the status line's address).
struct ipv6_view {
  static constexpr std::size_t max_dns = 3; // dhcp6::max_dns_servers (checked there)
  std::array<io::ipv6_address, web::ipv6::addresses> addresses{};
  std::uint8_t address_count = 0;
  std::array<io::ipv6_address, max_dns> dns{};
  std::uint8_t dns_count = 0;

  [[nodiscard]] std::span<const io::ipv6_address> usable() const noexcept {
    return {addresses.data(), address_count};
  }
  [[nodiscard]] std::span<const io::ipv6_address> dns_servers() const noexcept {
    return {dns.data(), dns_count};
  }
  // The first address that is not link-local (SLAAC's or DHCPv6's), or the unspecified
  // address.
  [[nodiscard]] io::ipv6_address global() const noexcept {
    for (const auto& a : usable())
      if (!a.is_link_local())
        return a;
    return {};
  }
  bool operator==(const ipv6_view&) const = default;
};

} // namespace vtr::web_host
