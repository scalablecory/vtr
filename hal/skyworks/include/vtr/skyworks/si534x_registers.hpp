// The Si5340/Si5341's registers, and the plain types that the driver (si534x.hpp, which
// includes this) takes and gives. Addresses are 0xPPAA, page and register. Sources: the
// Si5341/40 Rev D data sheet Rev. 1.1 and Family Reference Manual Rev. 1.3 ("RM").
#pragma once

#include <cstdint>
#include <span>

namespace vtr::skyworks::si534x {

namespace reg {
inline constexpr std::uint8_t page = 0x01;         // on every page
inline constexpr std::uint8_t device_ready = 0xFE; // on every page
inline constexpr std::uint16_t pn_base = 0x0002;   // 2 bytes, one BCD digit per nibble
inline constexpr std::uint16_t grade = 0x0004;
inline constexpr std::uint16_t device_rev = 0x0005;
inline constexpr std::uint16_t status = 0x000C;
inline constexpr std::uint16_t los_in = 0x000D;
inline constexpr std::uint16_t status_sticky = 0x0011;
inline constexpr std::uint16_t los_in_sticky = 0x0012;
inline constexpr std::uint16_t soft_rst = 0x001C;
inline constexpr std::uint16_t hard_rst = 0x001E;
inline constexpr std::uint16_t outall_disable_low = 0x0102;
inline constexpr std::uint16_t n_update_all = 0x0338;
inline constexpr std::uint16_t io_vdd_sel = 0x0943;
inline constexpr std::uint16_t n_pibyp = 0x0A04;
inline constexpr std::uint16_t preamble_a = 0x0B24;
inline constexpr std::uint16_t preamble_b = 0x0B25;
// N dividers (0 to 3 on the Si5340): NUM at 0x0302, 11 apart (6 bytes, 44 bits, least
// significant first), DEN right after it (4 bytes), then the update bit at 0x030C (RM
// Tables 14.160 to 14.166).
constexpr std::uint16_t n_num(unsigned divider) noexcept {
  return static_cast<std::uint16_t>(0x0302 + 11 * divider);
}
constexpr std::uint16_t n_den(unsigned divider) noexcept {
  return static_cast<std::uint16_t>(0x0308 + 11 * divider);
}
constexpr std::uint16_t n_update(unsigned divider) noexcept {
  return static_cast<std::uint16_t>(0x030C + 11 * divider);
}
} // namespace reg

namespace status_bit {
inline constexpr std::uint8_t sysincal = 1u << 0;
inline constexpr std::uint8_t losxaxb = 1u << 1;
inline constexpr std::uint8_t losref = 1u << 2;
inline constexpr std::uint8_t lol = 1u << 3;
inline constexpr std::uint8_t smb_timeout = 1u << 5;
} // namespace status_bit

inline constexpr std::uint8_t ready_value = 0x0F;
inline constexpr unsigned n_dividers = 4; // Si5340: N0 to N3
inline constexpr std::uint64_t num_max = (std::uint64_t{1} << 44) - 1;

// One line of a register list.
struct reg_write {
  std::uint16_t address = 0;
  std::uint8_t value = 0;
};

// Which part answers, from its registers 0x0002 to 0x0005.
struct identity {
  std::uint16_t part = 0;    // 0x5340 for an Si5340
  std::uint8_t grade = 0;    // 0 = A, 1 = B, 2 = C, 3 = D
  std::uint8_t revision = 0; // DEVICE_REV
  // Grades A and B have fractional output dividers (DCO); C and D are integer only.
  [[nodiscard]] constexpr bool fractional() const noexcept { return grade <= 1; }
  [[nodiscard]] constexpr bool new_preamble() const noexcept { return revision >= 2; }
};

// The flags of one look at the chip, now and since they were last cleared.
struct status {
  std::uint8_t flags = 0;  // 0x000C: status_bit
  std::uint8_t los = 0;    // 0x000D: LOS per input [FB_IN IN2 IN1 IN0]
  std::uint8_t sticky = 0; // 0x0011: the same bits, latched until cleared
  std::uint8_t los_sticky = 0;
  [[nodiscard]] constexpr bool locked() const noexcept {
    return (flags & (status_bit::sysincal | status_bit::lol)) == 0;
  }
};

// An output divider: it divides by num / den.
struct n_divider {
  std::uint64_t num = 0; // 44 bits
  std::uint32_t den = 0;
};

// How long the driver waits for the chip, and how often it asks.
struct timing {
  std::uint32_t poll_us = 1'000;
  std::uint32_t ready_max_us = 20'000;      // tRDY: 15 ms after POR (data sheet Table 5.x)
  std::uint32_t preamble_wait_us = 300'000; // RM 7.1 step 2
  std::uint32_t lock_max_us = 500'000;      // tSTART 45 ms plus tACQ 150 ms, with margin
};

// The part to expect, and the host it is wired to.
struct options {
  std::uint16_t part = 0x5340;
  bool io_3v3 = true; // the host's I/O is 3.3 V: IO_VDD_SEL is set and kept set
};

// Whether a register list can be loaded as is: not one that writes the registers bring-up
// writes itself, or that would clear IO_VDD_SEL on a 3.3 V host.
constexpr bool list_writable(std::span<const reg_write> list, const options& host) noexcept {
  for (const reg_write& w : list) {
    const auto lo = static_cast<std::uint8_t>(w.address);
    if (lo == reg::page || lo == reg::device_ready || w.address == reg::soft_rst ||
        w.address == reg::hard_rst || w.address == reg::preamble_a || w.address == reg::preamble_b)
      return false;
    if (host.io_3v3 && w.address == reg::io_vdd_sel && (w.value & 1u) == 0)
      return false;
  }
  return true;
}

} // namespace vtr::skyworks::si534x
