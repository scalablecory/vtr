// What a driver has to know of a serial NOR flash part: its size, how it is addressed, its
// page and erase sizes with their times, and how it reports that it is busy or that it
// failed. The part's SFDP table gives most of it (vtr/spi_nor/sfdp.hpp); a board corrects
// or supplies it where the table is wrong or missing (device_config::correct).
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/time/time.hpp>

namespace vtr::spi_nor {

// How commands address the array.
enum class addressing : std::uint8_t {
  unknown,      // over 16 MiB with no method this driver has: refused
  three,        // three address bytes
  four_only,    // the part always takes four, with the same opcodes
  four_opcodes, // opcodes of their own for four address bytes, whatever mode the part is in
  four_mode,    // a mode in which the opcodes take four: B7h enters it
  four_mode_write_enabled, // the same, B7h after a write enable (06h)
};

// How the part says that a program or an erase failed, besides leaving its write enable
// latch set.
enum class failure_flags : std::uint8_t {
  none,
  status_30h,  // status bits 5 (erase) and 6 (program), cleared by 30h
  status_82h,  // the same bits, cleared by 82h
  flag_status, // the flag status register (70h), cleared by 50h, which also says busy
};

// How long the part takes: to wait before looking, and at most.
struct duration_range {
  time::duration typical{}, most{};
  friend bool operator==(const duration_range&, const duration_range&) = default;
};

// One erase size.
struct erase_type {
  std::uint32_t bytes = 0; // a power of two; 0: no such type
  std::uint8_t opcode = 0;
  std::uint8_t opcode_four = 0; // its opcode for addressing::four_opcodes; 0: it has none
  duration_range takes{};
  friend bool operator==(const erase_type&, const erase_type&) = default;
};

// The times for a part whose table has none: with room over W25Q128JV's most (3 ms a
// page, 2 s for 64 KiB).
inline constexpr duration_range default_page_time{time::microseconds(400), time::milliseconds(10)};
inline constexpr duration_range default_erase_time{time::milliseconds(50), time::seconds(4)};

// The largest array three address bytes reach.
inline constexpr std::uint64_t three_byte_reach = std::uint64_t{1} << 24;
inline constexpr std::uint64_t four_byte_reach = std::uint64_t{1} << 32;

// A part. The erase types are sorted by size, the smallest first and the empty ones last;
// each covers the whole array.
struct part {
  std::uint64_t bytes = 0; // a multiple of the smallest erase type
  std::uint32_t page = 256;
  addressing address = addressing::unknown;
  // The part can be in a mode where its opcodes take four address bytes, and whoever used it
  // before may have left it there: a driver that sends three leaves the mode first.
  bool has_four_mode = false;
  failure_flags failures = failure_flags::none;
  duration_range page_takes = default_page_time;
  std::array<erase_type, 4> erases{};

  [[nodiscard]] constexpr std::uint32_t address_bytes() const noexcept {
    return address == addressing::three ? 3 : 4;
  }
  // Whether a driver can work with it.
  [[nodiscard]] constexpr bool valid() const noexcept {
    if (address == addressing::unknown || !std::has_single_bit(page) || erases[0].bytes == 0 ||
        bytes == 0 || bytes % erases[0].bytes != 0 ||
        bytes > (address == addressing::three ? three_byte_reach : four_byte_reach) ||
        page_takes.most <= time::duration{})
      return false;
    std::uint32_t last = 0;
    bool ended = false;
    for (const erase_type& type : erases) {
      ended = ended || type.bytes == 0;
      if (ended ? type.bytes != 0
                : !std::has_single_bit(type.bytes) || type.bytes <= last ||
                      type.takes.most <= time::duration{} ||
                      (address == addressing::four_opcodes && type.opcode_four == 0))
        return false;
      last = type.bytes;
    }
    return true;
  }
  friend bool operator==(const part&, const part&) = default;
};

// The three bytes a part answers 9Fh with: its manufacturer and two of its type. Parts that
// differ share one, so it decides nothing that the SFDP table says.
struct jedec_id {
  std::uint8_t manufacturer = 0;
  std::array<std::uint8_t, 2> type{};
  friend bool operator==(const jedec_id&, const jedec_id&) = default;
};

} // namespace vtr::spi_nor
