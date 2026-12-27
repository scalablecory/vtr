// Why net::find_services could not look, in words for a person.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::net {

// The code of what find_services throws; errors_of has a sentence for each.
enum class look_error : std::uint8_t {
  no_network,
  port_taken,
  not_allowed,
  not_heard,
  no_memory,
  bad_options,
};

constexpr error_list<look_error, 6> errors_of(look_error) noexcept {
  using enum look_error;
  return {"neighbors",
          {{no_network, "this machine is in no network with neighbors: no cable is plugged in, or "
                        "it has no address there"},
           {port_taken, "another program on this machine keeps UDP port 5353 for itself"},
           {not_allowed, "this system does not let the program look for its neighbors"},
           {not_heard, "this machine cannot ask its neighbors, or cannot hear them: a firewall may "
                       "forbid UDP port 5353"},
           {no_memory, "there is no memory or socket left to look for the neighbors"},
           {bad_options, "one of the options cannot be: `within` and `most` are over zero"}}};
}
constexpr errc to_errc(look_error code) noexcept {
  using enum look_error;
  switch (code) {
  case no_network:
    return errc::network_unreachable;
  case port_taken:
    return errc::address_in_use;
  case not_allowed:
  case not_heard:
    return errc::io_failure;
  case no_memory:
    return errc::no_space;
  case bad_options:
    break;
  }
  return errc::invalid_argument;
}

} // namespace vtr::net
