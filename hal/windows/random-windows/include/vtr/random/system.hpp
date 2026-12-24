// The system's source of random bytes under the name that a program for Linux and Windows
// uses on both (decision 0242 item 8). random-linux has a header of the same path; in CMake
// the component `random-system` is the one of the two for the system that is built for.
#pragma once

#include <vtr/random/bcrypt.hpp>

namespace vtr::random {

using system_source = bcrypt_source;

} // namespace vtr::random
