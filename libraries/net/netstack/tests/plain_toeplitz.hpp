// Toeplitz's hash as Microsoft Learn's "RSS Hashing Functions" writes it down: for each bit of
// the input that is set, the key's first 32 bits; then the key moves on by a bit. What the
// tests and the fuzz target hold receive_spread against.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::net::testing {

inline std::uint32_t plain_toeplitz(std::array<std::byte, 40> key,
                                    std::span<const std::byte> input) noexcept {
  std::uint32_t result = 0;
  for (const std::byte byte : input)
    for (int bit = 7; bit >= 0; --bit) {
      if ((std::to_integer<unsigned>(byte) >> bit & 1) != 0)
        result ^= std::to_integer<std::uint32_t>(key[0]) << 24 |
                  std::to_integer<std::uint32_t>(key[1]) << 16 |
                  std::to_integer<std::uint32_t>(key[2]) << 8 |
                  std::to_integer<std::uint32_t>(key[3]);
      unsigned carried = 0;
      for (std::size_t i = key.size(); i-- > 0;) {
        const unsigned wide = std::to_integer<unsigned>(key[i]) << 1 | carried;
        key[i] = static_cast<std::byte>(wide & 0xff);
        carried = wide >> 8;
      }
    }
  return result;
}

} // namespace vtr::net::testing
