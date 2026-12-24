// Why the network controller did not start, for a person.
#pragma once

#include <vtr/cadence/gem.hpp>

// guide: why
inline const char* why(vtr::cadence::gem_init_error error) {
  using enum vtr::cadence::gem_init_error;
  switch (error) {
  case not_gem:
    return "another or an older controller is at this address, or none";
  case unsupported:
    return "a kind of this controller that the driver does not know";
  case no_mac:
    return "it has no address of its own: give one in the configuration";
  case no_buffers:
    return "there are too few buffers, or they are smaller than 2048 bytes";
  case no_memory:
    return "the rings are too small, not on a multiple of 64, or out of its reach";
  case bad_config:
    return "a ring's size or the clock is not possible";
  }
  return "?";
}
// guide: end
