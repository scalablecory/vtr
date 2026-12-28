// What a net::machine is made with (machine.hpp), and what is said of a value that will not do.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/core/failure.hpp>
#include <vtr/net/stack_config.hpp>
#include <vtr/net_config/detail/dhcp_part.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// The field of a machine_config whose value is refused, with invalid_argument.
enum class machine_config_error : std::uint8_t {
  hostname,
  patience,
  cable_patience,
  connections,
  listeners,
  udp_sockets,
  ipv6_addresses,
  ipv6_groups,
  ipv6_routers,
};
constexpr error_list<machine_config_error, 9> errors_of(machine_config_error) noexcept {
  using enum machine_config_error;
  return {"machine_config",
          {{hostname, "hostname has letters, digits, hyphens and dots, 1 to 63 of them"},
           {patience, "patience is a time from zero on"},
           {cable_patience, "cable_patience is a time from zero on"},
           {connections, "limits.connections is 2147483647 at most"},
           {listeners, "limits.listeners is 2147483647 at most"},
           {udp_sockets, "limits.udp_sockets is 4 to 4294967294: the machine itself needs 4, to "
                         "ask for its addresses and for names"},
           {ipv6_addresses, "limits.ipv6_addresses is 2 to 16, one of them for the machine's own "
                            "cable alone"},
           {ipv6_groups, "limits.ipv6_groups is 64 at most"},
           {ipv6_routers, "limits.ipv6_routers is 255 at most"}}};
}

// What a machine is made with. Every field has a value that will do.
struct machine_config {
  // What the DHCP server may list the machine as: letters, digits, hyphens and dots, 63 at most.
  // Copied. Null: no name.
  const char* hostname = nullptr;
  // How long a connect or a lookup waits for an address or a name server. A DHCP server is asked
  // the fourth time after 25 to 31 s, and 5 more go by until its address can be used: so three
  // lost messages do not end a program's start. Where no server is, this is what it costs.
  time::duration patience = time::seconds(40);
  // How long the cable may be out before what is open ends. A card needs some 3 s of it to
  // agree with the other end once the cable is back.
  time::duration cable_patience = time::seconds(10);
  // The secret behind the machine's own IPv6 addresses. Who keeps one gets the same addresses
  // after each start (RFC 7217 5); without, they are others each time.
  std::optional<random::key> address_secret{};
  // How many connections, listeners and sockets it may have at once. A 0 is as usual: 4 IPv6
  // addresses, and for the rest what stack_limits says. So `{.connections = 100}` changes that
  // alone.
  stack_limits limits{};

  // The limits that a machine with this has: `limits`, and the usual ones for what is 0 there.
  [[nodiscard]] constexpr stack_limits all_limits() const noexcept {
    const stack_limits usual{.ipv6_addresses = 4};
    stack_limits all = limits;
    for (std::size_t stack_limits::* const each :
         {&stack_limits::connections, &stack_limits::listeners, &stack_limits::udp_sockets,
          &stack_limits::arp_pending, &stack_limits::reassembly, &stack_limits::path_mtus,
          &stack_limits::groups, &stack_limits::routes, &stack_limits::ipv6_addresses,
          &stack_limits::ipv6_neighbors, &stack_limits::ipv6_groups, &stack_limits::ipv6_reassembly,
          &stack_limits::ipv6_routers, &stack_limits::ipv6_prefixes,
          &stack_limits::ipv6_destinations})
      if (all.*each == 0)
        all.*each = usual.*each;
    return all;
  }
  // The first field that will not do; nothing when all will.
  [[nodiscard]] constexpr std::optional<machine_config_error> refused() const noexcept {
    using field = machine_config_error;
    if (!detail::valid_host_name(hostname))
      return field::hostname;
    if (patience < time::duration::zero())
      return field::patience;
    if (cable_patience < time::duration::zero())
      return field::cable_patience;
    const stack_limits all = all_limits();
    if (all.connections > 0x7fffffff)
      return field::connections;
    if (all.listeners > 0x7fffffff)
      return field::listeners;
    if (all.udp_sockets < 4 || all.udp_sockets > 0xfffffffe)
      return field::udp_sockets;
    if (all.ipv6_addresses < 2 || all.ipv6_addresses > 16)
      return field::ipv6_addresses;
    if (all.ipv6_groups > 64)
      return field::ipv6_groups;
    if (all.ipv6_routers > 255)
      return field::ipv6_routers;
    return std::nullopt;
  }
  [[nodiscard]] constexpr bool valid() const noexcept { return !refused(); }
};

} // namespace vtr::net
