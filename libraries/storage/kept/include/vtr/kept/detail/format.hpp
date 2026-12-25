// What `kept` writes on a medium, byte by byte (the README's "On the medium" has the tables).
// The bytes that are read are a stranger's until these functions say otherwise. Nothing here
// touches a device.
//
// The format cannot change: media hold it. `tests/kept_format_test.cpp` has it as fixed bytes.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/core/crc32.hpp>
#include <vtr/core/endian.hpp>

namespace vtr::kept::detail {

inline constexpr std::size_t head_bytes = 64; // the value's bytes follow
inline constexpr std::size_t mark_bytes = 32; // each in pages, or a sector, of its own
inline constexpr std::size_t name_bytes = 32; // the rest of a shorter name is zero
using name_field = std::array<std::byte, name_bytes>;

constexpr std::array<std::byte, 8> signature(const char (&text)[8], std::uint8_t last) noexcept {
  std::array<std::byte, 8> bytes{};
  for (std::size_t i = 0; i < 7; ++i)
    bytes[i] = static_cast<std::byte>(text[i]);
  bytes[7] = std::byte{last};
  return bytes;
}
// The last byte is the format's number.
inline constexpr std::array<std::byte, 8> head_signature = signature("vtrkept", 2);
inline constexpr std::array<std::byte, 8> mark_signature = signature("vtrmark", 2);

// A rank past this is no rank: it leaves room to count on.
inline constexpr std::uint64_t highest_rank = std::uint64_t{1} << 62;

// What a head says about a copy.
struct head {
  std::uint32_t check = 0; // CRC-32 of the format's number, the head behind it and the value
  std::uint32_t size = 0;  // of the value, in bytes
  std::uint64_t rank = 0;  // the copy with the higher one is in force
  std::uint32_t version = 0;
  bool empty = false; // claimed, and nothing was saved yet
};

// Whose bytes stand where a copy may be. `other`: a program's with another name. `other_format`:
// this program's, written by a `kept` with another format than this one.
enum class owner : std::uint8_t { stranger, other, other_format, us };

struct read_head {
  owner whose = owner::stranger;
  bool sound = false; // with `us`: the fields make sense
  head it;            // `check` and `size` in each format, the others with `us`
};

// `bytes`: at least head_bytes. What it says holds once the caller has compared `check` with
// the bytes: a write that was cut can leave any head behind.
constexpr read_head parse_head(std::span<const std::byte> bytes, const name_field& name) noexcept {
  const std::byte* p = bytes.data();
  if (!std::ranges::equal(bytes.first(7), std::span(head_signature).first(7)))
    return {};
  read_head found{.whose = owner::us,
                  .sound = false,
                  .it = {.check = load_le32(p + 8),
                         .size = load_le32(p + 12),
                         .rank = load_le64(p + 16),
                         .version = load_le32(p + 24),
                         .empty = load_le32(p + 28) == 1}};
  if (!std::ranges::equal(bytes.subspan(32, name_bytes), name))
    found.whose = owner::other;
  else if (bytes[7] != head_signature[7])
    found.whose = owner::other_format;
  found.sound = found.it.rank != 0 && found.it.rank <= highest_rank && load_le32(p + 28) <= 1 &&
                found.it.empty == (found.it.size == 0);
  return found;
}

// The CRC-32 of a copy, from its first piece (the head and what follows it); further pieces of
// the value go through crc32_update, and the last result through crc32_final. The format's
// number is in it, so that a broken copy does not pass for one of another format.
constexpr std::uint32_t start_check(std::span<const std::byte> first) noexcept {
  return crc32_update(crc32_update(crc32_init, first.subspan(7, 1)), first.subspan(12));
}

// Writes the head for `value` at the start of `out`, and the value behind it; the head's check
// is worked out here. `out`: at least both.
constexpr std::uint32_t write_copy(std::span<std::byte> out, head what, const name_field& name,
                                   std::span<const std::byte> value) noexcept {
  std::byte* p = out.data();
  std::ranges::copy(head_signature, p);
  store_le32(p + 12, what.size);
  store_le64(p + 16, what.rank);
  store_le32(p + 24, what.version);
  store_le32(p + 28, what.empty ? 1 : 0);
  std::ranges::copy(name, p + 32);
  std::ranges::copy(value, p + head_bytes);
  const std::uint32_t check = crc32_final(start_check(out.first(head_bytes + value.size())));
  store_le32(p + 8, check);
  return check;
}

// "The copy whose check this is was there to stay when I was written". An area's older mark
// does not count for its new copy: the rank is in the check, and each new copy has a higher one.
struct mark {
  std::uint32_t check = 0; // the copy's
  std::uint64_t rank = 0;  // the copy's; in flash a mark that confirms it has a higher one
};

// `bytes`: at least mark_bytes.
constexpr std::optional<mark> parse_mark(std::span<const std::byte> bytes) noexcept {
  const std::byte* p = bytes.data();
  if (!std::ranges::equal(bytes.first(8), mark_signature) ||
      load_le32(p + 8) != crc32(bytes.subspan(12, mark_bytes - 12)))
    return std::nullopt;
  const mark found{.check = load_le32(p + 12), .rank = load_le64(p + 16)};
  if (found.rank == 0 || found.rank > highest_rank)
    return std::nullopt;
  return found;
}

// `out`: at least mark_bytes.
constexpr void write_mark(std::span<std::byte> out, const mark& what) noexcept {
  std::byte* p = out.data();
  std::ranges::copy(mark_signature, p);
  store_le32(p + 12, what.check);
  store_le64(p + 16, what.rank);
  store_le64(p + 24, 0);
  store_le32(p + 8, crc32(std::span<const std::byte>(p + 12, mark_bytes - 12)));
}

} // namespace vtr::kept::detail
