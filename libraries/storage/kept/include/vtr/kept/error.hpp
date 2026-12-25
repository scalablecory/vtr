// What `kept` refuses, beside the failures of the device itself, with a text for a person.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::kept {

// Why a place cannot be used; value.hpp says which call gives which.
enum class error : std::uint8_t {
  foreign,       // neither copy is of this name: claim() takes the place whatever is there
  other_version, // the value in force has another version, or the same and another size
  damaged,       // both copies were this program's, and neither is whole
  no_room,       // the place does not fit on the device, or the value does not fit the place
  not_aligned,   // the place on blocks does not begin at a multiple of 4096 bytes
  small_page,    // a cut damages more of the chip than in_flash::page says
};

// What happened, for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::foreign:
    return "something else is kept in this place: nothing was changed";
  case error::other_version:
    return "what is kept here is of another version of the program, or its type was changed: "
           "nothing was changed";
  case error::damaged:
    return "what was kept here is damaged, and cannot be read any more";
  case error::no_room:
    return "this place does not fit on the device, or the device is not open";
  case error::not_aligned:
    return "this place has to begin at a multiple of 4096 bytes: on a disk with blocks of 512, "
           "at a block whose number is a multiple of 8";
  case error::small_page:
    return "a power cut can damage a larger piece of this chip than `page` says: set `page` to "
           "the page of the chip";
  }
  return "unknown error";
}

// The codes as details of a vtr failure (decision 0096).
inline constexpr error_domain kept_error_domain{
    "kept", [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const error_domain& domain_of(error) noexcept { return kept_error_domain; }

constexpr errc to_errc(error why) noexcept {
  switch (why) {
  case error::foreign:
    return errc::exists;
  case error::other_version:
    return errc::unsupported;
  case error::damaged:
    return errc::malformed;
  case error::not_aligned:
  case error::small_page:
    return errc::invalid_argument;
  case error::no_room:
    break;
  }
  return errc::out_of_range;
}

} // namespace vtr::kept
