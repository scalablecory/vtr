// The system's source of random bytes under the name that a program for Linux and Windows
// uses on both (decision 0242 item 8). random-windows has a header of the same path; in CMake
// the component `random-system` is the one of the two for the system that is built for.
#pragma once

#include <vtr/random/getrandom.hpp>

namespace vtr::random {

using system_source = getrandom_source;

} // namespace vtr::random
