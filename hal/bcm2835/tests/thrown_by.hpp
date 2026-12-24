// What one of the library's throwing calls threw: its own code, when the kind is the one
// expected. Shared by the tests of the drivers that throw (error.hpp).
#pragma once

#include <optional>
#include <vtr/bcm2835/error.hpp>

namespace vtr::bcm2835::testing {

// Calls `op` and gives the library's code it threw as `Kind`; nothing when it returned.
template <class Kind, class Op>
std::optional<error> thrown_by(Op op) {
  try {
    op();
  } catch (const Kind& caught) {
    if (caught.domain() == &errors)
      return static_cast<error>(caught.detail());
  }
  return std::nullopt;
}

} // namespace vtr::bcm2835::testing
