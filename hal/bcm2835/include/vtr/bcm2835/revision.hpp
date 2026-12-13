// Board and SoC detection from the board revision code: the word the firmware programs
// into OTP at manufacture and answers for the property tag 0x00010002 (firmware.hpp's
// board_revision), decoded as the Raspberry Pi documentation's "Raspberry Pi revision
// codes" describes it.
//
// New-style codes (bit 23 set): NOQu uuWu FMMM CCCC PPPP TTTT TTTT RRRR
//   N (31) overvoltage disallowed, O (30) OTP programming disallowed, Q (29) OTP reading
//   disallowed, W (25) warranty voided, M (22:20) memory 256 MB << M, C (19:16)
//   manufacturer, P (15:12) processor, T (11:4) type, R (3:0) revision.
// Old-style codes (bit 23 clear) are the first Pi's: 0x0002 to 0x0015 in the low 24 bits
// (bit 24 set when the warranty is voided), all BCM2835.
//
// The answer is untrusted input (a firmware bug, a board this image was not built for):
// decode_revision accepts any word, gives unknown for fields it has no name for, and never
// reads past its tables (bcm2835_firmware_fuzz). check_board compares it with what a
// composition was built for: the same board, another board with the same SoC (the drivers
// fit; QEMU's raspi3b stands in for the Zero 2 W), or another SoC (they do not).
#pragma once

#include <cstdint>
#include <string_view>

namespace vtr::bcm2835 {

enum class soc : std::uint8_t { bcm2835, bcm2836, bcm2837, bcm2711, bcm2712, unknown };

// The revision code's type field (new style); old-style codes map onto the same names.
enum class board_type : std::uint8_t {
  a = 0x00,
  b = 0x01,
  a_plus = 0x02,
  b_plus = 0x03,
  pi2_b = 0x04,
  alpha = 0x05,
  cm1 = 0x06,
  pi3_b = 0x08,
  zero = 0x09,
  cm3 = 0x0a,
  zero_w = 0x0c,
  pi3_b_plus = 0x0d,
  pi3_a_plus = 0x0e,
  cm3_plus = 0x10,
  pi4_b = 0x11,
  zero_2_w = 0x12,
  pi400 = 0x13,
  cm4 = 0x14,
  cm4s = 0x15,
  pi5 = 0x17,
  cm5 = 0x18,
  pi500 = 0x19,
  cm5_lite = 0x1a,
  unknown = 0xff,
};

enum class manufacturer : std::uint8_t {
  sony_uk = 0,
  egoman = 1,
  embest = 2,
  sony_japan = 3,
  embest_4 = 4,
  stadium = 5,
  qisda = 0xfe, // old-style codes only
  unknown = 0xff,
};

struct board_revision {
  std::uint32_t code = 0;
  bool new_style = false;
  board_type type = board_type::unknown;
  bcm2835::soc soc = soc::unknown;
  bcm2835::manufacturer maker = manufacturer::unknown;
  std::uint32_t memory_mb = 0; // 0: a field this decoder has no size for
  std::uint8_t revision = 0;   // the board's revision (new style: R; old style: 1 or 2)
  bool warranty_voided = false;
  bool otp_read_disallowed = false, otp_program_disallowed = false,
       overvoltage_disallowed = false;
};

namespace detail {
struct old_style {
  std::uint8_t code;
  board_type type;
  std::uint8_t rev;
  std::uint16_t memory_mb;
  manufacturer maker;
};
// The first Pi's codes (the documentation's old-style table).
inline constexpr old_style old_codes[] = {
    {0x02, board_type::b, 1, 256, manufacturer::egoman},
    {0x03, board_type::b, 1, 256, manufacturer::egoman},
    {0x04, board_type::b, 2, 256, manufacturer::sony_uk},
    {0x05, board_type::b, 2, 256, manufacturer::qisda},
    {0x06, board_type::b, 2, 256, manufacturer::egoman},
    {0x07, board_type::a, 2, 256, manufacturer::egoman},
    {0x08, board_type::a, 2, 256, manufacturer::sony_uk},
    {0x09, board_type::a, 2, 256, manufacturer::qisda},
    {0x0d, board_type::b, 2, 512, manufacturer::egoman},
    {0x0e, board_type::b, 2, 512, manufacturer::sony_uk},
    {0x0f, board_type::b, 2, 512, manufacturer::egoman},
    {0x10, board_type::b_plus, 1, 512, manufacturer::sony_uk},
    {0x11, board_type::cm1, 1, 512, manufacturer::sony_uk},
    {0x12, board_type::a_plus, 1, 256, manufacturer::sony_uk},
    {0x13, board_type::b_plus, 2, 512, manufacturer::embest},
    {0x14, board_type::cm1, 1, 512, manufacturer::embest},
    {0x15, board_type::a_plus, 1, 256, manufacturer::embest},
};
constexpr bool known_type(std::uint32_t t) noexcept {
  return t <= 0x1a && t != 0x07 && t != 0x0b && t != 0x0f && t != 0x16;
}
} // namespace detail

constexpr board_revision decode_revision(std::uint32_t code) noexcept {
  board_revision r;
  r.code = code;
  r.new_style = (code & (1u << 23)) != 0;
  if (!r.new_style) {
    r.warranty_voided = (code & (1u << 24)) != 0;
    const std::uint32_t low = code & 0x00ffffffu;
    for (const auto& o : detail::old_codes)
      if (o.code == low) {
        r.type = o.type;
        r.revision = o.rev;
        r.memory_mb = o.memory_mb;
        r.maker = o.maker;
        r.soc = soc::bcm2835;
      }
    return r;
  }
  r.overvoltage_disallowed = (code & (1u << 31)) != 0;
  r.otp_program_disallowed = (code & (1u << 30)) != 0;
  r.otp_read_disallowed = (code & (1u << 29)) != 0;
  r.warranty_voided = (code & (1u << 25)) != 0;
  const std::uint32_t mem = (code >> 20) & 7u, maker = (code >> 16) & 0xfu,
                      proc = (code >> 12) & 0xfu, type = (code >> 4) & 0xffu;
  r.memory_mb = mem <= 6 ? 256u << mem : 0;
  r.maker = maker <= 5 ? static_cast<manufacturer>(maker) : manufacturer::unknown;
  r.soc = proc <= 4 ? static_cast<soc>(proc) : soc::unknown;
  r.type = detail::known_type(type) ? static_cast<board_type>(type) : board_type::unknown;
  r.revision = static_cast<std::uint8_t>(code & 0xfu);
  return r;
}

constexpr std::string_view soc_name(soc s) noexcept {
  switch (s) {
  case soc::bcm2835:
    return "BCM2835";
  case soc::bcm2836:
    return "BCM2836";
  case soc::bcm2837:
    return "BCM2837";
  case soc::bcm2711:
    return "BCM2711";
  case soc::bcm2712:
    return "BCM2712";
  default:
    return "unknown SoC";
  }
}

// The tree's SoC compatible ("brcm,bcm2837").
constexpr std::string_view soc_compatible(soc s) noexcept {
  switch (s) {
  case soc::bcm2835:
    return "brcm,bcm2835";
  case soc::bcm2836:
    return "brcm,bcm2836";
  case soc::bcm2837:
    return "brcm,bcm2837";
  case soc::bcm2711:
    return "brcm,bcm2711";
  case soc::bcm2712:
    return "brcm,bcm2712";
  default:
    return {};
  }
}

// The Arm core's MIDR_EL1 part number for the SoC (Cortex-A7 0xc07, A53 0xd03, A72 0xd08,
// A76 0xd0b); 0 for the BCM2835's ARM1176, which reports no such part.
constexpr std::uint32_t soc_core_part(soc s) noexcept {
  switch (s) {
  case soc::bcm2836:
    return 0xc07;
  case soc::bcm2837:
    return 0xd03;
  case soc::bcm2711:
    return 0xd08;
  case soc::bcm2712:
    return 0xd0b;
  default:
    return 0;
  }
}

constexpr std::string_view board_name(board_type t) noexcept {
  switch (t) {
  case board_type::a:
    return "Raspberry Pi Model A";
  case board_type::b:
    return "Raspberry Pi Model B";
  case board_type::a_plus:
    return "Raspberry Pi Model A+";
  case board_type::b_plus:
    return "Raspberry Pi Model B+";
  case board_type::pi2_b:
    return "Raspberry Pi 2 Model B";
  case board_type::alpha:
    return "Raspberry Pi Alpha";
  case board_type::cm1:
    return "Raspberry Pi Compute Module 1";
  case board_type::pi3_b:
    return "Raspberry Pi 3 Model B";
  case board_type::zero:
    return "Raspberry Pi Zero";
  case board_type::cm3:
    return "Raspberry Pi Compute Module 3";
  case board_type::zero_w:
    return "Raspberry Pi Zero W";
  case board_type::pi3_b_plus:
    return "Raspberry Pi 3 Model B+";
  case board_type::pi3_a_plus:
    return "Raspberry Pi 3 Model A+";
  case board_type::cm3_plus:
    return "Raspberry Pi Compute Module 3+";
  case board_type::pi4_b:
    return "Raspberry Pi 4 Model B";
  case board_type::zero_2_w:
    return "Raspberry Pi Zero 2 W";
  case board_type::pi400:
    return "Raspberry Pi 400";
  case board_type::cm4:
    return "Raspberry Pi Compute Module 4";
  case board_type::cm4s:
    return "Raspberry Pi Compute Module 4S";
  case board_type::pi5:
    return "Raspberry Pi 5";
  case board_type::cm5:
    return "Raspberry Pi Compute Module 5";
  case board_type::pi500:
    return "Raspberry Pi 500";
  case board_type::cm5_lite:
    return "Raspberry Pi Compute Module 5 Lite";
  default:
    return "unknown board";
  }
}

// The tree's board compatible for the boards whose upstream trees name one
// ("raspberrypi,3-model-b"); empty for the others.
constexpr std::string_view board_compatible(board_type t) noexcept {
  switch (t) {
  case board_type::pi2_b:
    return "raspberrypi,2-model-b";
  case board_type::pi3_b:
    return "raspberrypi,3-model-b";
  case board_type::pi3_b_plus:
    return "raspberrypi,3-model-b-plus";
  case board_type::pi3_a_plus:
    return "raspberrypi,3-model-a-plus";
  case board_type::cm3:
    return "raspberrypi,3-compute-module";
  case board_type::zero_2_w:
    return "raspberrypi,model-zero-2-w";
  case board_type::pi4_b:
    return "raspberrypi,4-model-b";
  case board_type::pi400:
    return "raspberrypi,400";
  case board_type::cm4:
    return "raspberrypi,4-compute-module";
  case board_type::pi5:
    return "raspberrypi,5-model-b";
  default:
    return {};
  }
}

enum class board_match : std::uint8_t {
  same_board, // the board the composition was built for
  same_soc,   // another board with its SoC: the drivers fit, the board's wiring may not
  other_soc,  // another SoC: the composition's drivers do not fit it
  unknown,    // the code names no SoC this decoder knows
};

// How the running board (its revision) compares with the composition's board.
constexpr board_match check_board(const board_revision& r, board_type built_for,
                                  soc built_soc) noexcept {
  if (r.soc == soc::unknown)
    return board_match::unknown;
  if (r.soc != built_soc)
    return board_match::other_soc;
  return r.type == built_for ? board_match::same_board : board_match::same_soc;
}

constexpr std::string_view match_name(board_match m) noexcept {
  switch (m) {
  case board_match::same_board:
    return "the board it was built for";
  case board_match::same_soc:
    return "another board with its SoC";
  case board_match::other_soc:
    return "another SoC";
  default:
    return "an unknown SoC";
  }
}

} // namespace vtr::bcm2835
