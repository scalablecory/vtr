// The Windows entropy source: BCryptGenRandom from the system's generator, which needs no
// setup and does not run dry. A failure is false, never a weaker source in its place.
#pragma once

#include <cstddef>
#include <span>
#include <vtr/random/entropy.hpp>

namespace vtr::random {

// The system's generator: what a program keys its root generator from.
struct bcrypt_source {
  // Fills `out`, of any size. Any thread.
  [[nodiscard]] bool fill(std::span<std::byte> out) noexcept;
};
static_assert(entropy_source<bcrypt_source>);

namespace detail {
// How much of `left` bytes the next call asks for: Windows counts them in 32 bits.
constexpr std::size_t next_request(std::size_t left) noexcept {
  constexpr std::size_t most = std::size_t{1} << 30;
  return left < most ? left : most;
}
} // namespace detail

} // namespace vtr::random
