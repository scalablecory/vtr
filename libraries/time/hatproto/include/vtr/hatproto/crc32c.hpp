// CRC-32C (Castagnoli; iSCSI, RFC 3720 appendix B.4): reflected polynomial 0x82F63B78,
// initial value and final XOR 0xFFFFFFFF. The frame check of the GPSDO HAT's binary
// frames. Slice-by-8 over eight 256-entry tables (8 KiB, built at compile time), with a
// byte-at-a-time form for the tail and for comparison.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/endian.hpp>

namespace vtr::hatproto {

namespace detail {

inline constexpr std::uint32_t crc32c_poly = 0x82F63B78u;

using crc32c_tables_t = std::array<std::array<std::uint32_t, 256>, 8>;

consteval crc32c_tables_t make_crc32c_tables() {
  crc32c_tables_t t{};
  for (std::uint32_t i = 0; i < 256; ++i) {
    std::uint32_t c = i;
    for (int k = 0; k < 8; ++k)
      c = (c >> 1) ^ ((c & 1u) != 0 ? crc32c_poly : 0u);
    t[0][i] = c;
  }
  // t[k][i] is the CRC of byte i followed by k zero bytes.
  for (std::size_t k = 1; k < 8; ++k)
    for (std::size_t i = 0; i < 256; ++i)
      t[k][i] = (t[k - 1][i] >> 8) ^ t[0][t[k - 1][i] & 0xffu];
  return t;
}

inline constexpr crc32c_tables_t crc32c_tables = make_crc32c_tables();

} // namespace detail

// The running register's starting value.
constexpr std::uint32_t crc32c_init = 0xFFFFFFFFu;

// Continues a CRC over `data`. `state` is the running register (start with
// crc32c_init); crc32c_final turns it into the check value. Byte at a time.
constexpr std::uint32_t crc32c_update_bytewise(std::uint32_t state,
                                               std::span<const std::byte> data) noexcept {
  const auto& t = detail::crc32c_tables[0];
  for (const std::byte b : data)
    state = (state >> 8) ^ t[(state ^ std::to_integer<std::uint32_t>(b)) & 0xffu];
  return state;
}

// The same, eight bytes per step.
constexpr std::uint32_t crc32c_update(std::uint32_t state,
                                      std::span<const std::byte> data) noexcept {
  const auto& t = detail::crc32c_tables;
  const std::byte* p = data.data();
  std::size_t n = data.size();
  while (n >= 8) {
    const std::uint32_t lo = load_le32(p) ^ state;
    const std::uint32_t hi = load_le32(p + 4);
    state = t[7][lo & 0xffu] ^ t[6][(lo >> 8) & 0xffu] ^ t[5][(lo >> 16) & 0xffu] ^ t[4][lo >> 24] ^
            t[3][hi & 0xffu] ^ t[2][(hi >> 8) & 0xffu] ^ t[1][(hi >> 16) & 0xffu] ^ t[0][hi >> 24];
    p += 8;
    n -= 8;
  }
  return crc32c_update_bytewise(state, {p, n});
}

// The check value of a finished running register.
constexpr std::uint32_t crc32c_final(std::uint32_t state) noexcept { return state ^ 0xFFFFFFFFu; }

// The check value of `data`: crc32c("123456789") == 0xE3069283.
constexpr std::uint32_t crc32c(std::span<const std::byte> data) noexcept {
  return crc32c_final(crc32c_update(crc32c_init, data));
}

} // namespace vtr::hatproto
