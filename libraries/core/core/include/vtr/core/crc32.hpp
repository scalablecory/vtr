// CRC-32 as Ethernet, GPT (UEFI 2.10 5.3.2), PNG and gzip use it: IEEE 802.3, reflected,
// polynomial 0xEDB88320, initial value and final XOR 0xFFFFFFFF. Incremental: crc32_update over
// pieces, then crc32_final; crc32 for one span. The 1 KiB table is built at compile time.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr {

namespace detail {
consteval std::array<std::uint32_t, 256> make_crc32_table() noexcept {
  std::array<std::uint32_t, 256> table{};
  for (std::uint32_t i = 0; i < 256; ++i) {
    std::uint32_t c = i;
    for (int bit = 0; bit < 8; ++bit)
      c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
    table[i] = c;
  }
  return table;
}
inline constexpr std::array<std::uint32_t, 256> crc32_table = make_crc32_table();
} // namespace detail

inline constexpr std::uint32_t crc32_init = 0xffffffffu;
constexpr std::uint32_t crc32_update(std::uint32_t state,
                                     std::span<const std::byte> bytes) noexcept {
  for (std::byte b : bytes)
    state = detail::crc32_table[(state ^ std::to_integer<std::uint32_t>(b)) & 0xff] ^ (state >> 8);
  return state;
}
constexpr std::uint32_t crc32_final(std::uint32_t state) noexcept { return state ^ 0xffffffffu; }
constexpr std::uint32_t crc32(std::span<const std::byte> bytes) noexcept {
  return crc32_final(crc32_update(crc32_init, bytes));
}

} // namespace vtr
