// What to take from the lists Windows gives, apart from asking for them, so that the tests can
// pass lists of their own.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2ipdef.h>
#include <ws2tcpip.h>

#include <iphlpapi.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/iphelper/network.hpp>

namespace vtr::iphelper::detail {

inline std::optional<io::ipv4_address> ipv4_of(const ::SOCKET_ADDRESS& from) noexcept {
  if (from.lpSockaddr == nullptr || from.lpSockaddr->sa_family != AF_INET)
    return std::nullopt;
  const auto* in = reinterpret_cast<const ::sockaddr_in*>(from.lpSockaddr);
  return io::ipv4_address{::ntohl(in->sin_addr.s_addr)};
}
inline std::optional<io::ipv6_address> ipv6_of(const ::SOCKET_ADDRESS& from) noexcept {
  if (from.lpSockaddr == nullptr || from.lpSockaddr->sa_family != AF_INET6)
    return std::nullopt;
  const auto* in = reinterpret_cast<const ::sockaddr_in6*>(from.lpSockaddr);
  io::ipv6_address address;
  std::memcpy(address.bytes.data(), &in->sin6_addr, address.bytes.size());
  return address;
}

// fec0:0:0:ffff::1 to ::3: what Windows says when nobody set an IPv6 server. No host answers
// there (RFC 3879 withdrew the range).
constexpr bool is_placeholder(const io::ipv6_address& server) noexcept {
  for (std::uint16_t last = 1; last <= 3; ++last)
    if (server == io::ipv6_address::from_groups(0xfec0, 0, 0, 0xffff, 0, 0, 0, last))
      return true;
  return false;
}

// `server` as the caller's kind of address, or nothing when it is to be skipped.
inline std::optional<io::ipv4_address> usable(const ::SOCKET_ADDRESS& server,
                                              io::ipv4_address /*kind*/) noexcept {
  return ipv4_of(server);
}
inline std::optional<io::ipv6_address> usable(const ::SOCKET_ADDRESS& server,
                                              const io::ipv6_address& /*kind*/) noexcept {
  if (const auto v4 = ipv4_of(server))
    return io::ipv6_address::mapped(*v4);
  const auto v6 = ipv6_of(server);
  if (!v6 || v6->is_link_local() || is_placeholder(*v6))
    return std::nullopt;
  return v6;
}

// The adapters of `first`'s list whose servers and suffixes count, in the order they do.
inline std::vector<const ::IP_ADAPTER_ADDRESSES*>
adapters_in_use(const ::IP_ADAPTER_ADDRESSES* first) {
  std::vector<const ::IP_ADAPTER_ADDRESSES*> adapters;
  for (const auto* each = first; each != nullptr; each = each->Next)
    if (each->OperStatus == IfOperStatusUp && each->IfType != IF_TYPE_SOFTWARE_LOOPBACK)
      adapters.push_back(each);
  std::ranges::stable_sort(adapters, {}, [](const ::IP_ADAPTER_ADDRESSES* each) {
    return std::min(each->Ipv4Metric, each->Ipv6Metric);
  });
  return adapters;
}

template <class T>
void add_once(std::vector<T>& to, T each) {
  if (!std::ranges::contains(to, each))
    to.push_back(std::move(each));
}

template <class Address>
std::vector<Address> servers_of(const std::vector<const ::IP_ADAPTER_ADDRESSES*>& adapters) {
  std::vector<Address> servers;
  for (const auto* adapter : adapters)
    for (const auto* server = adapter->FirstDnsServerAddress; server != nullptr;
         server = server->Next)
      if (const auto address = usable(server->Address, Address{}))
        add_once(servers, *address);
  return servers;
}

// name_servers, from the adapters in `first`'s list.
template <class Address>
std::size_t select_name_servers(const ::IP_ADAPTER_ADDRESSES* first, std::span<Address> out) {
  const auto servers = servers_of<Address>(adapters_in_use(first));
  const std::size_t count = std::min(servers.size(), out.size());
  std::ranges::copy_n(servers.begin(), static_cast<std::ptrdiff_t>(count), out.begin());
  return count;
}

// `text` in UTF-8; empty when it is not UTF-16.
inline std::string utf8(std::wstring_view text) {
  // A UTF-16 unit is at most three bytes. 0 for an empty text and for a refused one.
  std::string out(text.size() * 3, '\0');
  const int size = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                         static_cast<int>(text.size()), out.data(),
                                         static_cast<int>(out.size()), nullptr, nullptr);
  out.resize(static_cast<std::size_t>(size));
  return out;
}

// read_name_settings, from the adapters in `first`'s list, the machine's own domain and the
// machine's list of suffixes, which has commas between them.
inline name_settings select_name_settings(const ::IP_ADAPTER_ADDRESSES* first,
                                          std::wstring_view domain, std::wstring_view list) {
  const auto adapters = adapters_in_use(first);
  name_settings out{.servers = servers_of<io::ipv6_address>(adapters), .suffixes = {}};
  const auto add = [&out](std::wstring_view suffix) {
    if (std::string text = utf8(suffix); !text.empty())
      add_once(out.suffixes, std::move(text));
  };
  constexpr std::wstring_view between = L", \t";
  while (true) {
    list.remove_prefix(std::min(list.find_first_not_of(between), list.size()));
    if (list.empty())
      break;
    const std::size_t end = std::min(list.find_first_of(between), list.size());
    add(list.substr(0, end));
    list.remove_prefix(end);
  }
  if (!out.suffixes.empty())
    return out;
  add(domain);
  for (const auto* adapter : adapters) {
    if (adapter->DnsSuffix != nullptr)
      add(adapter->DnsSuffix);
    for (const auto* each = adapter->FirstDnsSuffix; each != nullptr; each = each->Next)
      add(each->String);
  }
  return out;
}

// What stands for "anywhere outside" when the default interface is looked for: 192.0.2.1 and
// 2001:db8::1, kept for documentation (RFC 5737, RFC 3849), so that nobody has a network
// there. A VPN's routes cover them, whether it lays one, two or many over the default route.
constexpr std::array<std::uint8_t, 4> outside4{192, 0, 2, 1};
constexpr std::array<std::uint8_t, 16> outside6{0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0,
                                                0,    0,    0,    0,    0, 0, 0, 1};
// The longest route that counts: what networks tell each other on the Internet is no longer.
// A longer one is about a few hosts.
constexpr std::uint8_t longest4 = 24, longest6 = 48;

// Whether `route` leads to `to`, an address in network byte order.
inline bool covers(const ::MIB_IPFORWARD_ROW2& route, std::span<const std::uint8_t> to) noexcept {
  const ::SOCKADDR_INET& prefix = route.DestinationPrefix.Prefix;
  std::array<std::uint8_t, 16> from{};
  if (to.size() == outside4.size())
    std::memcpy(from.data(), &prefix.Ipv4.sin_addr, outside4.size());
  else
    std::memcpy(from.data(), &prefix.Ipv6.sin6_addr, outside6.size());
  const std::size_t bits = route.DestinationPrefix.PrefixLength;
  for (std::size_t bit = 0; bit < bits; ++bit)
    if (((from[bit / 8] ^ to[bit / 8]) >> (7 - bit % 8) & 1) != 0)
      return false;
  return true;
}

// default_interface, or with `v6` default_interface6, from `routes`, which are all of that
// family. Windows' own rule, for the address outside: the longest route, then the lowest cost.
// `metric_of(index)` is a connected interface's metric, or nothing for one that is not.
template <class MetricOf>
std::uint32_t select_default(std::span<const ::MIB_IPFORWARD_ROW2> routes, bool v6,
                             MetricOf metric_of) {
  const auto outside =
      v6 ? std::span<const std::uint8_t>(outside6) : std::span<const std::uint8_t>(outside4);
  std::uint32_t index = 0;
  std::uint8_t longest = 0;
  std::uint64_t lowest = 0;
  for (const ::MIB_IPFORWARD_ROW2& route : routes) {
    const std::uint8_t length = route.DestinationPrefix.PrefixLength;
    if (length < longest || length > (v6 ? longest6 : longest4) || route.Loopback ||
        !covers(route, outside))
      continue;
    const std::optional<::ULONG> metric = metric_of(route.InterfaceIndex);
    if (!metric)
      continue;
    const std::uint64_t cost = std::uint64_t{route.Metric} + *metric; // which may pass 32 bits
    if (index == 0 || length > longest || cost < lowest) {
      index = route.InterfaceIndex;
      longest = length;
      lowest = cost;
    }
  }
  return index;
}

// read_interface, from the adapters in `first`'s list.
inline interface_state select_interface(const ::IP_ADAPTER_ADDRESSES* first, std::uint32_t index,
                                        std::span<address6> out) noexcept {
  interface_state state;
  if (index == 0)
    return state;
  // An adapter without IPv4 has no index for it, and likewise for IPv6.
  while (first != nullptr && first->IfIndex != index && first->Ipv6IfIndex != index)
    first = first->Next;
  if (first == nullptr)
    return state;
  state.index = index;
  state.running = first->OperStatus == IfOperStatusUp;
  for (const auto* each = first->FirstUnicastAddress; each != nullptr; each = each->Next) {
    if (each->DadState != IpDadStatePreferred && each->DadState != IpDadStateDeprecated)
      continue;
    const auto v4 = ipv4_of(each->Address);
    const auto v6 = ipv6_of(each->Address);
    if (v4 && state.address.is_any()) {
      const unsigned prefix = std::min<unsigned>(each->OnLinkPrefixLength, 32);
      state.address = *v4;
      state.mask = {prefix == 0 ? 0 : 0xffffffffu << (32 - prefix)};
    } else if (v6 && state.count6 < out.size()) {
      out[state.count6++] = {*v6, std::min<std::uint8_t>(each->OnLinkPrefixLength, 128)};
    }
  }
  return state;
}

} // namespace vtr::iphelper::detail
