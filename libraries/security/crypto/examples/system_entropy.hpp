// The system's own source of bytes that nobody can guess, for keys and nonces.
#pragma once

#ifdef _WIN32
#include <vtr/random/bcrypt.hpp> // vtr::random-windows
using system_entropy = vtr::random::bcrypt_source;
#else
#include <vtr/random/getrandom.hpp> // vtr::random-linux
using system_entropy = vtr::random::getrandom_source;
#endif
