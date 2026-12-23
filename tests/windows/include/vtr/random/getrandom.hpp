// `random::getrandom_source` by Windows' source, for the programs of this directory, which
// were written for random-linux.
#pragma once

#include <vtr/random/bcrypt.hpp>

namespace vtr::random {
using getrandom_source = bcrypt_source;
} // namespace vtr::random
