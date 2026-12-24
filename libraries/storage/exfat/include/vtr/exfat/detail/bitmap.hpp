// A search in one sector of the allocation bitmap (exFAT 7.1.5), 64 clusters at a time.
// volume's alloc_step() (`exfat_table_impl.hpp`) calls it; it is not included on its own.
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

} // namespace vtr::exfat::detail
