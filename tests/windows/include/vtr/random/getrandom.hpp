// `random::getrandom_source` from Windows' generator, for the programs of this directory.
// There is no Windows entropy component yet (plan/phase-13g-virtual-machines.md).
#pragma once

#include <cstddef>
#include <span>
#include <vtr/random/entropy.hpp>

namespace vtr::random {
// Fills from BCryptGenRandom.
struct getrandom_source {
  bool fill(std::span<std::byte> out) noexcept; // entropy.cpp
};
static_assert(entropy_source<getrandom_source>);
} // namespace vtr::random
