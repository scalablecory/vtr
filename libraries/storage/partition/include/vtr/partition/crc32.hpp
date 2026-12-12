// CRC-32 as GPT uses it (UEFI 2.10 5.3.2): IEEE 802.3, reflected, polynomial 0xEDB88320,
// initial value and final XOR 0xFFFFFFFF. Incremental: crc32_update over pieces, then
// crc32_final; crc32 for one span. The 1 KiB table is built at compile time.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::partition {

namespace detail {
constexpr std::array<std::uint32_t, 256> make_crc_table() noexcept {
  std::array<std::uint32_t, 256> t{};
  for (std::uint32_t i = 0; i < 256; ++i) {
    std::uint32_t c = i;
    for (int k = 0; k < 8; ++k)
      c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
    t[i] = c;
  }
  return t;
}
inline constexpr std::array<std::uint32_t, 256> crc_table = make_crc_table();
} // namespace detail

inline constexpr std::uint32_t crc32_init = 0xffffffffu;
constexpr std::uint32_t crc32_update(std::uint32_t c, std::span<const std::byte> s) noexcept {
  for (std::byte b : s)
    c = detail::crc_table[(c ^ std::to_integer<std::uint32_t>(b)) & 0xff] ^ (c >> 8);
  return c;
}
constexpr std::uint32_t crc32_final(std::uint32_t c) noexcept { return c ^ 0xffffffffu; }
constexpr std::uint32_t crc32(std::span<const std::byte> s) noexcept {
  return crc32_final(crc32_update(crc32_init, s));
}

} // namespace vtr::partition
