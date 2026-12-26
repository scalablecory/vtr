// The random numbers of a made_up_network: a function of its seed, so for a test alone.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/random/entropy.hpp>

namespace vtr::net::testing {

// It does not say that it is predictable (random/predictable.hpp): a program under test makes its
// keys from it as from its system's.
class made_up_chance {
public:
  explicit made_up_chance(std::uint64_t seed) noexcept : numbers_(seed) {}
  [[nodiscard]] bool fill(std::span<std::byte> out) noexcept {
    used_ = true;
    return numbers_.fill(out);
  }
  // Whether anybody took one.
  [[nodiscard]] bool used() const noexcept { return used_; }

private:
  random::seeded_source numbers_;
  bool used_ = false;
};
static_assert(random::entropy_source<made_up_chance>);

} // namespace vtr::net::testing
