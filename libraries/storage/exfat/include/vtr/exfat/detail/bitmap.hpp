// A search and a count in sectors of the allocation bitmap (exFAT 7.1.5), 64 clusters at a time.
// volume's alloc_step() and free_bytes() (`exfat_table_impl.hpp`) call them; it is not included
// on its own.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/endian.hpp>

namespace vtr::exfat::detail {

// The first clear bit of `bits` in [from, to), numbered as the bitmap numbers clusters: the
// lowest bit of the first byte is 0. `to` when they are all set. `bits` is a multiple of 8
// bytes long and holds bit `to` - 1.
constexpr std::uint32_t first_clear_bit(std::span<const std::byte> bits, std::uint32_t from,
                                        std::uint32_t to) noexcept {
  while (from < to) {
    const std::uint32_t skipped = from % 64;
    const std::uint64_t clear = ~load_le64(bits.data() + from / 64 * 8) >> skipped;
    if (clear != 0) {
      const std::uint32_t found = from + static_cast<std::uint32_t>(std::countr_zero(clear));
      return found < to ? found : to;
    }
    from += 64 - skipped;
  }
  return to;
}

// How many of the first `count` bits of `bits` are clear. `bits` is as long as above.
constexpr std::uint32_t clear_bits(std::span<const std::byte> bits, std::uint64_t count) noexcept {
  std::uint32_t clear = 0;
  for (std::size_t at = 0; count != 0; at += 8) {
    std::uint64_t word = ~load_le64(bits.data() + at);
    if (count < 64)
      word &= (std::uint64_t{1} << count) - 1;
    clear += static_cast<std::uint32_t>(std::popcount(word));
    count -= count < 64 ? count : 64;
  }
  return clear;
}

} // namespace vtr::exfat::detail
