// A server's password (vtr/web/password.hpp) as one value of fixed size, for a place in flash or
// on a disk that keeps such (vtr/kept/value.hpp).
#pragma once

#include <array>

namespace vtr::web {

// Whoever reads one can sign in. It is copied as its bytes, and nobody wipes the copies but the
// server its own.
struct kept_password {
  std::array<char, 12> characters{}; // digits and small letters without i, l, o and u
};

} // namespace vtr::web
