// What the SFDP tables of some parts say, as facts to build a table from
// (vtr/spi_nor/testing/sfdp_image.hpp): decoded from the tables that QEMU's
// `hw/block/m25p80_sfdp.c` gives its parts, for the parser's tests and its fuzz seeds.
#pragma once

#include <vtr/spi_nor/testing/sfdp_image.hpp>

namespace vtr::spi_nor::testing {

struct known_part {
  const char* name;
  sfdp_facts facts;
};

inline constexpr std::uint64_t mib = 1024 * 1024;
inline constexpr std::array<sfdp_erase, 4> no_times{
    {{12, 0x20, {}, 0}, {15, 0x52, {}, 0}, {16, 0xd8, {}, 0}, {}}};
// Winbond's large parts: 64, 128 and 160 ms.
inline constexpr std::array<sfdp_erase, 4> winbond_erases{
    {{12, 0x20, {3, 1}, 0x21}, {15, 0x52, {7, 1}, 0}, {16, 0xd8, {9, 1}, 0xdc}, {}}};
inline constexpr std::array<sfdp_erase, 4> micron_erases{
    {{12, 0x20, {2, 1}, 0x21}, {17, 0xd8, {11, 1}, 0xdc}, {15, 0x52, {6, 1}, 0x5c}, {}}};
inline constexpr std::array<sfdp_erase, 4> macronix_erases{
    {{12, 0x20, {29, 0}, 0x21}, {15, 0x52, {9, 1}, 0x5c}, {16, 0xd8, {17, 1}, 0xdc}, {}}};
// Two erase types, and nothing of the later dwords.
inline constexpr sfdp_facts first_revision(std::uint64_t bytes,
                                           const std::array<sfdp_erase, 4>& erases) {
  return {.minor = 0, .dwords = 9, .address_code = 1, .bytes = bytes, .erases = erases};
}

inline constexpr known_part known_parts[] = {
    {"n25q256a", first_revision(32 * mib, {{{12, 0x20, {}, 0}, {16, 0xd8, {}, 0}, {}, {}}})},
    {"mt35xu01g",
     {.address_code = 1,
      .bytes = 128 * mib,
      .erases = micron_erases,
      .erase_multiplier = 4,
      .page_typical = {14, 0},
      .page_multiplier = 11,
      .busy_in_status = false,
      .busy_in_flags = true,
      .enter_four = 0x36,
      .instruction_table = true}},
    {"mx25l25635f", first_revision(32 * mib, no_times)},
    {"mx66l1g45g",
     {.address_code = 1,
      .bytes = 128 * mib,
      .erases = macronix_erases,
      .erase_multiplier = 6,
      .page_typical = {31, 0},
      .page_multiplier = 5,
      .enter_four = 0x85,
      .instruction_table = true}},
    {"w25q512jv",
     {.address_code = 1,
      .bytes = 64 * mib,
      .erases = winbond_erases,
      .erase_multiplier = 6,
      .page_typical = {10, 1},
      .page_multiplier = 2,
      .enter_four = 0xa5,
      .instruction_table = true}},
    {"w25q80bl",
     {.minor = 5,
      .bytes = 1 * mib,
      .erases = {{{12, 0x20, {2, 1}, 0}, {15, 0x52, {7, 1}, 0}, {16, 0xd8, {9, 1}, 0}, {}}},
      .erase_multiplier = 3,
      .page_typical = {12, 1},
      .page_multiplier = 1,
      .enter_four = 0x80}},
    {"is25wp256",
     {.bytes = 32 * mib,
      .erases = {{{12, 0x20, {2, 1}, 0}, {15, 0x52, {9, 1}, 0}, {16, 0xd8, {18, 1}, 0}, {}}},
      .erase_multiplier = 3,
      .page_typical = {24, 0},
      .page_multiplier = 2,
      .enter_four = 0xa9}},
};

constexpr const known_part& known(std::string_view name) {
  for (const known_part& one : known_parts)
    if (name == one.name)
      return one;
  __builtin_trap();
}

} // namespace vtr::spi_nor::testing
