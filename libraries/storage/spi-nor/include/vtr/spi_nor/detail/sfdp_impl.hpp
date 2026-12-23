// The bodies of spi_nor::sfdp_reader (vtr/spi_nor/sfdp.hpp, which has the contract and the
// sources, and includes this file at its end; include that header).
#pragma once

#include <vtr/core/panic.hpp>
#include <vtr/spi_nor/sfdp.hpp>

namespace vtr::spi_nor {

namespace detail::sfdp {

inline constexpr std::uint32_t area = 1u << 24; // bytes that a 24-bit pointer reaches
inline constexpr std::uint32_t header_bytes = 8;
inline constexpr std::uint16_t basic_id = 0xff00, instructions_id = 0xff84, map_id = 0xff81;
inline constexpr std::uint32_t basic_dwords_least = 9, basic_dwords_used = 16;
inline constexpr std::uint32_t instruction_dwords = 2;

inline std::uint32_t byte_at(std::span<const std::byte> bytes, std::size_t i) noexcept {
  return std::to_integer<std::uint32_t>(bytes[i]);
}
inline std::uint32_t dword_at(std::span<const std::byte> bytes, std::size_t i) noexcept {
  return byte_at(bytes, 4 * i) | byte_at(bytes, 4 * i + 1) << 8 | byte_at(bytes, 4 * i + 2) << 16 |
         byte_at(bytes, 4 * i + 3) << 24;
}
constexpr std::uint32_t field(std::uint32_t value, unsigned low, unsigned bits) noexcept {
  return value >> low & ((1u << bits) - 1);
}

// The opcode for four address bytes of an erase opcode that has one by convention.
constexpr std::uint8_t erase_opcode_four(std::uint8_t opcode) noexcept {
  switch (opcode) {
  case 0x20:
    return 0x21;
  case 0x52:
    return 0x5c;
  case 0xd8:
    return 0xdc;
  default:
    return 0;
  }
}

} // namespace detail::sfdp

inline std::optional<sfdp_range> sfdp_reader::next() const noexcept {
  using namespace detail::sfdp;
  if (status_ != sfdp_status::reading)
    return std::nullopt;
  switch (stage_) {
  case stage::header:
    return sfdp_range{0, header_bytes};
  case stage::parameter_headers:
    return sfdp_range{header_bytes * (header_ + 1), header_bytes};
  case stage::basic:
    return sfdp_range{basic_.address,
                      4 * std::min<std::uint32_t>(basic_.dwords, basic_dwords_used)};
  case stage::instructions:
    return sfdp_range{instructions_.address, 4 * instruction_dwords};
  case stage::sector_map:
    return sfdp_range{map_.address + 4 * map_read_,
                      std::min(most_at_once, 4 * (map_.dwords - map_read_))};
  }
  return std::nullopt;
}

inline void sfdp_reader::feed(std::span<const std::byte> bytes) noexcept {
  const std::optional<sfdp_range> wanted = next();
  VTR_ASSERT(wanted && bytes.size() == wanted->bytes);
  switch (stage_) {
  case stage::header:
    return feed_header(bytes);
  case stage::parameter_headers:
    return feed_parameter_header(bytes);
  case stage::basic:
    return feed_basic(bytes);
  case stage::instructions:
    return feed_instructions(bytes);
  case stage::sector_map:
    return feed_sector_map(bytes);
  }
}

inline void sfdp_reader::feed_header(std::span<const std::byte> bytes) noexcept {
  using namespace detail::sfdp;
  if (dword_at(bytes, 0) != 0x50444653) // "SFDP"
    return end(sfdp_status::no_table);
  if (byte_at(bytes, 5) != 1) // the major revision
    return end(sfdp_status::unsupported);
  headers_ = byte_at(bytes, 6) + 1;
  stage_ = stage::parameter_headers;
}

inline void sfdp_reader::feed_parameter_header(std::span<const std::byte> bytes) noexcept {
  using namespace detail::sfdp;
  const auto id = static_cast<std::uint16_t>(byte_at(bytes, 0) | byte_at(bytes, 7) << 8);
  const table found{field(dword_at(bytes, 1), 0, 24), static_cast<std::uint8_t>(byte_at(bytes, 1)),
                    static_cast<std::uint8_t>(byte_at(bytes, 3))};
  const bool known_major = byte_at(bytes, 2) == 1;
  const bool inside = found.address + 4u * found.dwords <= area;
  if (known_major && id == basic_id && found.dwords >= basic_dwords_least) {
    if (!inside)
      return end(sfdp_status::malformed);
    if (basic_.dwords == 0 || found.minor > basic_.minor ||
        (found.minor == basic_.minor && found.dwords > basic_.dwords))
      basic_ = found;
  } else if (known_major && id == instructions_id && found.dwords >= instruction_dwords) {
    if (!inside)
      return end(sfdp_status::malformed);
    instructions_ = found;
  } else if (id == map_id) {
    // Unlike the others, one that cannot be read is not passed over: without it an erase
    // size that is not there everywhere would be used everywhere.
    if (!known_major || found.dwords == 0 || !inside)
      return end(sfdp_status::malformed);
    map_ = found;
  }
  if (++header_ < headers_)
    return;
  if (basic_.dwords == 0)
    return end(sfdp_status::unsupported);
  stage_ = stage::basic;
}

inline void sfdp_reader::feed_basic(std::span<const std::byte> bytes) noexcept {
  using namespace detail::sfdp;
  const std::size_t dwords = bytes.size() / 4;
  const auto dword = [bytes](std::size_t n) { return dword_at(bytes, n - 1); }; // from 1
  address_code_ = field(dword(1), 17, 2);

  // Dword 2, the size in bits: less one, or its power of two.
  const std::uint32_t density = dword(2);
  if ((density >> 31) != 0) {
    const std::uint32_t exponent = density & 0x7fffffff;
    if (exponent > 35)
      return end(sfdp_status::unsupported);
    if (exponent < 3)
      return end(sfdp_status::malformed);
    part_.bytes = std::uint64_t{1} << (exponent - 3);
  } else {
    if (density % 8 != 7)
      return end(sfdp_status::malformed);
    part_.bytes = (std::uint64_t{density} + 1) / 8;
  }

  // Dwords 8 and 9: four erase types, each a power of two and an opcode. Dword 10: their
  // times, and by how much the longest exceeds them.
  const bool has_times = dwords >= 11;
  const std::uint32_t times = has_times ? dword(10) : 0;
  constexpr std::array<std::int64_t, 4> erase_unit_ms{1, 16, 128, 1000};
  for (unsigned i = 0; i < part_.erases.size(); ++i) {
    const std::uint32_t half = dword(8 + i / 2) >> (16 * (i % 2));
    const std::uint32_t exponent = field(half, 0, 8);
    if (exponent == 0)
      continue;
    if (exponent < 8 || exponent > 31)
      return end(sfdp_status::malformed);
    erase_type& type = part_.erases[i];
    type.bytes = 1u << exponent;
    type.opcode = static_cast<std::uint8_t>(field(half, 8, 8));
    type.takes = default_erase_time;
    if (has_times) {
      const std::uint32_t count = field(times, 4 + 7 * i, 5) + 1;
      type.takes.typical = time::milliseconds(count * erase_unit_ms[field(times, 9 + 7 * i, 2)]);
      type.takes.most = type.takes.typical * (2 * (std::int64_t{field(times, 0, 4)} + 1));
    }
  }

  // Dword 11: the page's size and time.
  if (has_times) {
    part_.page = 1u << field(dword(11), 4, 4);
    const std::uint32_t count = field(dword(11), 8, 5) + 1;
    part_.page_takes.typical = time::microseconds(count * (field(dword(11), 13, 1) != 0 ? 64 : 8));
    part_.page_takes.most =
        part_.page_takes.typical * (2 * (std::int64_t{field(dword(11), 0, 4)} + 1));
  }
  // Dword 14: which register says busy. Bit 2: the status register; bit 3: the flag status
  // register. The first is used where the part has both.
  if (dwords >= 14 && field(dword(14), 2, 2) == 2)
    part_.failures = failure_flags::flag_status;
  // Dword 16: how the part is brought to four address bytes.
  if (dwords >= 16)
    enter_four_ = field(dword(16), 24, 8);
  after(stage::basic);
}

inline void sfdp_reader::feed_instructions(std::span<const std::byte> bytes) noexcept {
  using namespace detail::sfdp;
  // Dword 1: which instructions have a form with four address bytes. Bit 1: the fast read
  // (0Ch), bit 6: the page program (12h), bits 9 to 12: the erase types, whose opcodes are
  // the bytes of dword 2.
  const std::uint32_t has = dword_at(bytes, 0);
  four_instructions_ = field(has, 1, 1) != 0 && field(has, 6, 1) != 0;
  for (unsigned i = 0; i < part_.erases.size(); ++i)
    if (field(has, 9 + i, 1) != 0)
      part_.erases[i].opcode_four = static_cast<std::uint8_t>(byte_at(bytes, 4 + i));
  after(stage::instructions);
}

inline void sfdp_reader::feed_sector_map(std::span<const std::byte> bytes) noexcept {
  for (std::size_t i = 0; i < bytes.size() / 4 && status_ == sfdp_status::reading && !map_done_;
       ++i)
    sector_map_dword(detail::sfdp::dword_at(bytes, i));
  if (status_ != sfdp_status::reading)
    return;
  if (map_done_)
    return after(stage::sector_map);
  map_read_ += static_cast<std::uint32_t>(bytes.size() / 4);
  if (map_read_ == map_.dwords)
    end(sfdp_status::malformed); // it ran out before its last map did
}

// One dword of the sector map: a descriptor's first (bit 1: a map, or else a command that
// tells which map is in use, whose second dword is its address; bit 0: the last), or one of
// a map's regions (bits 31 to 8: its size in 256-byte units, less one; bits 3 to 0: the
// erase types it has).
inline void sfdp_reader::sector_map_dword(std::uint32_t dword) noexcept {
  using namespace detail::sfdp;
  if (left_ == 0) {
    in_map_ = field(dword, 1, 1) != 0;
    last_map_ = in_map_ && field(dword, 0, 1) != 0;
    left_ = in_map_ ? field(dword, 16, 8) + 1 : 1;
    regions_ = 0;
    return;
  }
  --left_;
  if (!in_map_)
    return;
  regions_ += (std::uint64_t{field(dword, 8, 24)} + 1) * 256;
  everywhere_ &= static_cast<std::uint8_t>(field(dword, 0, 4));
  if (left_ != 0)
    return;
  if (regions_ != part_.bytes)
    return end(sfdp_status::malformed);
  map_done_ = last_map_;
}

inline void sfdp_reader::after(stage done) noexcept {
  if (done < stage::instructions && instructions_.dwords != 0)
    stage_ = stage::instructions;
  else if (done < stage::sector_map && map_.dwords != 0)
    stage_ = stage::sector_map;
  else
    finish();
}

inline void sfdp_reader::choose_addressing() noexcept {
  using namespace detail::sfdp;
  part_.has_four_mode = address_code_ == 1 || field(enter_four_, 0, 2) != 0;
  bool converted = false;
  if (address_code_ == 2 || field(enter_four_, 6, 1) != 0) {
    part_.address = addressing::four_only;
  } else if (part_.bytes <= three_byte_reach) {
    part_.address = addressing::three;
  } else if (four_instructions_) {
    part_.address = addressing::four_opcodes;
  } else if (field(enter_four_, 5, 1) != 0) {
    part_.address = addressing::four_opcodes; // which ones is convention
    converted = true;
  } else if (field(enter_four_, 0, 1) != 0) {
    part_.address = addressing::four_mode;
  } else if (field(enter_four_, 1, 1) != 0) {
    part_.address = addressing::four_mode_write_enabled;
  }
  for (erase_type& type : part_.erases) {
    if (converted)
      type.opcode_four = erase_opcode_four(type.opcode);
    if (part_.address == addressing::four_opcodes && type.opcode_four == 0)
      type = {};
  }
}

inline void sfdp_reader::finish() noexcept {
  for (unsigned i = 0; i < part_.erases.size(); ++i)
    if (const std::uint32_t unit = part_.erases[i].bytes;
        (everywhere_ >> i & 1) == 0 || (unit != 0 && part_.bytes % unit != 0))
      part_.erases[i] = {};
  choose_addressing();
  // By size, the empty ones last, and one of each size.
  std::ranges::sort(part_.erases, {}, [](const erase_type& type) { return type.bytes - 1; });
  for (std::size_t i = 1; i < part_.erases.size();) {
    if (part_.erases[i].bytes == 0 || part_.erases[i].bytes != part_.erases[i - 1].bytes) {
      ++i;
      continue;
    }
    std::ranges::move(part_.erases.begin() + static_cast<std::ptrdiff_t>(i) + 1, part_.erases.end(),
                      part_.erases.begin() + static_cast<std::ptrdiff_t>(i));
    part_.erases.back() = {};
  }
  end(part_.erases[0].bytes == 0 ? sfdp_status::unsupported : sfdp_status::ready);
}

} // namespace vtr::spi_nor
