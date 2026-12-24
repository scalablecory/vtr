// The SCSI commands a USB stick needs and the answers to them (SCSI Primary Commands 4, and
// SCSI Block Commands 3 for those that name blocks), as mass_storage.hpp sends them: command
// descriptor blocks, and parsers of INQUIRY, REQUEST SENSE, READ CAPACITY and MODE SENSE data.
// SCSI fields are big endian.
//
// Everything a parser reads came from the device: each takes what arrived, however short, and
// returns nothing for data that cannot be used. None reads past its input.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace vtr::usb::scsi {

namespace op {
inline constexpr std::uint8_t test_unit_ready = 0x00, request_sense = 0x03, inquiry = 0x12,
                              mode_sense_6 = 0x1a, read_capacity_10 = 0x25, read_10 = 0x28,
                              write_10 = 0x2a, synchronize_cache_10 = 0x35, read_16 = 0x88,
                              write_16 = 0x8a, service_action_in_16 = 0x9e;
inline constexpr std::uint8_t action_read_capacity_16 = 0x10;
} // namespace op

// The bytes asked for of each answer.
inline constexpr std::uint8_t inquiry_bytes = 36, sense_bytes = 18, capacity_10_bytes = 8,
                              capacity_16_bytes = 32;
// MODE SENSE(6) of every page asks for this many: some sticks stall any other size.
inline constexpr std::uint8_t mode_sense_bytes = 192;

// A command descriptor block of 6, 10 or 16 bytes.
struct command {
  std::array<std::uint8_t, 16> bytes{};
  std::uint8_t size = 0;
};

namespace detail {
template <std::size_t N>
constexpr void put_be(command& c, std::size_t at, std::uint64_t value) noexcept {
  for (std::size_t i = 0; i < N; ++i)
    c.bytes[at + i] = static_cast<std::uint8_t>(value >> (8 * (N - 1 - i)));
}
template <std::size_t N>
constexpr std::uint64_t get_be(std::span<const std::byte> s, std::size_t at) noexcept {
  std::uint64_t value = 0;
  for (std::size_t i = 0; i < N; ++i)
    value = (value << 8) | std::to_integer<std::uint8_t>(s[at + i]);
  return value;
}
} // namespace detail

constexpr command test_unit_ready() noexcept { return {{op::test_unit_ready}, 6}; }
constexpr command request_sense() noexcept {
  return {{op::request_sense, 0, 0, 0, sense_bytes}, 6};
}
constexpr command inquiry() noexcept { return {{op::inquiry, 0, 0, 0, inquiry_bytes}, 6}; }
constexpr command mode_sense() noexcept { // page 3Fh: all of them
  return {{op::mode_sense_6, 0, 0x3f, 0, mode_sense_bytes}, 6};
}
constexpr command read_capacity_10() noexcept { return {{op::read_capacity_10}, 10}; }
constexpr command read_capacity_16() noexcept {
  return {{op::service_action_in_16, op::action_read_capacity_16, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
           capacity_16_bytes},
          16};
}
constexpr command synchronize_cache() noexcept { // from block 0, count 0: all of them
  return {{op::synchronize_cache_10}, 10};
}
// READ or WRITE of `count` blocks at `lba`: the 10-byte form where both fit it.
constexpr command transfer(bool write, std::uint64_t lba, std::uint32_t count) noexcept {
  command c;
  if (lba <= 0xffff'ffff && count <= 0xffff) {
    c.size = 10;
    c.bytes[0] = write ? op::write_10 : op::read_10;
    detail::put_be<4>(c, 2, lba);
    detail::put_be<2>(c, 7, count);
  } else {
    c.size = 16;
    c.bytes[0] = write ? op::write_16 : op::read_16;
    detail::put_be<8>(c, 2, lba);
    detail::put_be<4>(c, 10, count);
  }
  return c;
}

// The class of failure a sense names; a unit may send others.
enum class sense_key : std::uint8_t {
  no_sense = 0,
  recovered_error = 1,
  not_ready = 2,
  medium_error = 3,
  hardware_error = 4,
  illegal_request = 5,
  unit_attention = 6,
  data_protect = 7,
  aborted_command = 11,
};
// Why a command failed: the key, and the additional sense code and its qualifier.
struct sense {
  sense_key key = sense_key::no_sense;
  std::uint8_t code = 0, qualifier = 0;
  // About an earlier command, a write out of the cache for one, whose status had been good. The
  // command that got it was not carried out.
  bool deferred = false;
};
// Additional sense codes the driver acts on (Primary Commands 4, annex D).
inline constexpr std::uint8_t code_not_ready = 0x04, code_reset = 0x29, code_changed = 0x2a,
                              code_medium_changed = 0x28, code_no_medium = 0x3a,
                              code_commands_cleared = 0x2f;
inline constexpr std::uint8_t qualifier_capacity_changed = 0x09; // of code_changed
inline constexpr std::uint8_t qualifier_power_loss = 0x01;       // of code_commands_cleared

// Whether the unit's cache may have lost writes that had completed: a deferred error, or a
// power loss. A reset counts whatever its qualifier: 00h says "power on, reset, or bus device
// reset", and a unit that cannot tell them apart, or does not, sends that one.
constexpr bool may_lose_cache(const sense& why) noexcept {
  if (why.deferred)
    return why.key != sense_key::no_sense && why.key != sense_key::recovered_error;
  return why.code == code_reset ||
         (why.code == code_commands_cleared && why.qualifier == qualifier_power_loss);
}

// Fixed format (response codes 70h, 71h) or descriptor format (72h, 73h). The code is 0 where
// the data ends before it.
constexpr std::optional<sense> parse_sense(std::span<const std::byte> data) noexcept {
  if (data.size() < 3)
    return std::nullopt;
  const auto at = [&](std::size_t i) {
    return i < data.size() ? std::to_integer<std::uint8_t>(data[i]) : std::uint8_t{0};
  };
  const std::uint8_t response = at(0) & 0x7f;
  if (response == 0x72 || response == 0x73)
    return sense{static_cast<sense_key>(at(1) & 0x0f), at(2), at(3), response == 0x73};
  if (response != 0x70 && response != 0x71)
    return std::nullopt;
  // Byte 7 is the length of what follows it: a code beyond that is not one.
  const std::size_t end = std::size_t{8} + at(7);
  return sense{static_cast<sense_key>(at(2) & 0x0f), end > 12 ? at(12) : std::uint8_t{0},
               end > 13 ? at(13) : std::uint8_t{0}, response == 0x71};
}

// What a unit says it is.
struct identity {
  std::uint8_t type = 0; // peripheral device type: 0 is a disk
  bool removable = false;
  // Printable ASCII, spaces at the end removed, and a terminator. Other bytes are '.'.
  std::array<char, 9> vendor{};
  std::array<char, 17> product{};
};
// Nothing for fewer than 5 bytes, or for a logical unit that is not there (qualifier not 0).
constexpr std::optional<identity> parse_inquiry(std::span<const std::byte> data) noexcept {
  if (data.size() < 5 || (std::to_integer<std::uint8_t>(data[0]) & 0xe0) != 0)
    return std::nullopt;
  identity id;
  id.type = std::to_integer<std::uint8_t>(data[0]) & 0x1f;
  id.removable = (std::to_integer<std::uint8_t>(data[1]) & 0x80) != 0;
  const auto text = [&](std::span<char> out, std::size_t from) {
    std::size_t used = 0;
    for (std::size_t i = 0; i + 1 < out.size() && from + i < data.size(); ++i) {
      const auto c = std::to_integer<std::uint8_t>(data[from + i]);
      out[i] = c >= 0x20 && c < 0x7f ? static_cast<char>(c) : '.';
      if (out[i] != ' ')
        used = i + 1;
    }
    for (std::size_t i = used; i < out.size(); ++i)
      out[i] = 0;
  };
  text(id.vendor, 8);
  text(id.product, 16);
  return id;
}

// A medium's size.
struct capacity {
  std::uint64_t blocks = 0;
  std::uint32_t block_size = 0;
};
// The largest logical block taken.
inline constexpr std::uint32_t max_block_size = 4096;
// Whether a medium of this shape can be used: blocks of 512 to 4096 bytes, a power of two, and
// a size in bytes that fits 63 bits.
constexpr bool usable(const capacity& medium) noexcept {
  return medium.block_size >= 512 && medium.block_size <= max_block_size &&
         std::has_single_bit(medium.block_size) && medium.blocks != 0 &&
         medium.blocks <= (std::uint64_t{1} << 63) / medium.block_size;
}
// READ CAPACITY(10): `blocks` 0 when the medium has more than the answer can say (last block
// FFFFFFFFh: READ CAPACITY(16) says how many). Nothing for fewer than 8 bytes.
constexpr std::optional<capacity> parse_capacity_10(std::span<const std::byte> data) noexcept {
  if (data.size() < capacity_10_bytes)
    return std::nullopt;
  const std::uint64_t last = detail::get_be<4>(data, 0);
  return capacity{last == 0xffff'ffff ? 0 : last + 1,
                  static_cast<std::uint32_t>(detail::get_be<4>(data, 4))};
}
// READ CAPACITY(16). Nothing for fewer than 12 bytes; `blocks` 0 for a last block of 2^64 - 1.
constexpr std::optional<capacity> parse_capacity_16(std::span<const std::byte> data) noexcept {
  if (data.size() < 12)
    return std::nullopt;
  return capacity{detail::get_be<8>(data, 0) + 1,
                  static_cast<std::uint32_t>(detail::get_be<4>(data, 8))};
}

// The write-protect bit of a MODE SENSE(6) answer's header. False when the header is short.
constexpr bool parse_write_protect(std::span<const std::byte> data) noexcept {
  return data.size() >= 4 && (std::to_integer<std::uint8_t>(data[2]) & 0x80) != 0;
}

} // namespace vtr::usb::scsi
