// Why a program on this computer has no network card, or no board. The card also gives each as a
// sentence with the device's name and the command that cures it (card_options::tell).
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::desk {

// Thrown as `io_failure`, and as `invalid_argument` for bad_name.
enum class error : std::uint8_t {
  bad_name = 1,
  no_device,
  down,
  taken,
  not_allowed,
  no_tap,
  not_a_tap,
  no_room,
  no_ring,
};
constexpr auto errors_of(error) noexcept {
  return vtr::list_errors<error>(
      "desk", {{error::bad_name, "a network device's name has 1 to 15 bytes"},
               {error::no_device, "there is no such network device"},
               {error::down, "the network device is down"},
               {error::taken, "another program has the network device"},
               {error::not_allowed, "this user may not use the network device"},
               {error::no_tap, "this Linux has no TAP devices"},
               {error::not_a_tap, "the network device is no TAP device"},
               {error::no_room, "this process has no memory left, or no file descriptor"},
               {error::no_ring, "this Linux gives no io_uring to this program"}});
}

} // namespace vtr::desk
