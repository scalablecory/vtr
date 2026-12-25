// The registers of a BSC I²C master (BCM2835 ARM Peripherals manual, 3.2) and its clock
// divider. bsc.hpp says what each register does; the driver and its model include this file.
#pragma once

#include <cstdint>

namespace vtr::bcm2835 {

namespace bsc_regs {
inline constexpr std::uint32_t c = 0x00, s = 0x04, dlen = 0x08, a = 0x0c, fifo = 0x10, div = 0x14,
                               del = 0x18, clkt = 0x1c;
inline constexpr std::uint32_t c_i2cen = 1u << 15, c_intr = 1u << 10, c_intt = 1u << 9,
                               c_intd = 1u << 8, c_st = 1u << 7, c_clear = 3u << 4, c_read = 1u;
inline constexpr std::uint32_t s_clkt = 1u << 9, s_err = 1u << 8, s_rxf = 1u << 7, s_txe = 1u << 6,
                               s_rxd = 1u << 5, s_txd = 1u << 4, s_rxr = 1u << 3, s_txw = 1u << 2,
                               s_done = 1u << 1, s_ta = 1u;
} // namespace bsc_regs

inline constexpr std::uint32_t bsc_fifo_depth = 16;
inline constexpr std::uint32_t bsc_max_cdiv = 0xfffe;    // CDIV's 16 bits, even
inline constexpr std::uint32_t bsc_max_segment = 0xffff; // DLEN's width

// The divider for a device whose highest rate is max_hz: the smallest even CDIV with
// core_hz / CDIV <= max_hz, or 0 when even bsc_max_cdiv is too fast.
constexpr std::uint32_t bsc_divider(std::uint32_t core_hz, std::uint32_t max_hz) noexcept {
  if (max_hz == 0)
    return 0;
  std::uint64_t d = (std::uint64_t{core_hz} + max_hz - 1) / max_hz;
  if (d < 2)
    d = 2;
  d += d & 1u;
  return d > bsc_max_cdiv ? 0 : static_cast<std::uint32_t>(d);
}

} // namespace vtr::bcm2835
