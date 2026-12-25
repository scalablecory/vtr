// Big-endian (network byte order) and little-endian loads and stores of 16, 32 and 64 bits
// on bytes of any alignment. constexpr, so tables and test vectors can be built at compile
// time. Two forms of each:
//
//   load_be32(file, 16)   four bytes from place 16 of a span. A place that is not wholly in
//                         it is a mistake of the caller's and panics, in every build. Input
//                         from a stranger can be short: check its length first, and refuse it.
//   load_be32(p)          four bytes at a pointer, unchecked: for a parser that has checked
//                         the whole of what it reads.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/panic.hpp>

namespace vtr {

constexpr std::uint16_t load_be16(const std::byte* p) noexcept {
  return static_cast<std::uint16_t>((std::to_integer<unsigned>(p[0]) << 8) |
                                    std::to_integer<unsigned>(p[1]));
}
constexpr std::uint32_t load_be32(const std::byte* p) noexcept {
  return (std::to_integer<std::uint32_t>(p[0]) << 24) |
         (std::to_integer<std::uint32_t>(p[1]) << 16) |
         (std::to_integer<std::uint32_t>(p[2]) << 8) | std::to_integer<std::uint32_t>(p[3]);
}
constexpr void store_be16(std::byte* p, std::uint16_t v) noexcept {
  p[0] = static_cast<std::byte>(v >> 8);
  p[1] = static_cast<std::byte>(v);
}
constexpr void store_be32(std::byte* p, std::uint32_t v) noexcept {
  p[0] = static_cast<std::byte>(v >> 24);
  p[1] = static_cast<std::byte>(v >> 16);
  p[2] = static_cast<std::byte>(v >> 8);
  p[3] = static_cast<std::byte>(v);
}
constexpr std::uint16_t load_le16(const std::byte* p) noexcept {
  return static_cast<std::uint16_t>(std::to_integer<unsigned>(p[0]) |
                                    (std::to_integer<unsigned>(p[1]) << 8));
}
constexpr std::uint32_t load_le32(const std::byte* p) noexcept {
  return std::to_integer<std::uint32_t>(p[0]) | (std::to_integer<std::uint32_t>(p[1]) << 8) |
         (std::to_integer<std::uint32_t>(p[2]) << 16) |
         (std::to_integer<std::uint32_t>(p[3]) << 24);
}
constexpr std::uint64_t load_le64(const std::byte* p) noexcept {
  return std::uint64_t{load_le32(p)} | (std::uint64_t{load_le32(p + 4)} << 32);
}
constexpr void store_le16(std::byte* p, std::uint16_t v) noexcept {
  p[0] = static_cast<std::byte>(v);
  p[1] = static_cast<std::byte>(v >> 8);
}
constexpr void store_le32(std::byte* p, std::uint32_t v) noexcept {
  for (int i = 0; i < 4; ++i)
    p[i] = static_cast<std::byte>(v >> (8 * i));
}
constexpr void store_le64(std::byte* p, std::uint64_t v) noexcept {
  for (int i = 0; i < 8; ++i)
    p[i] = static_cast<std::byte>(v >> (8 * i));
}
constexpr std::uint64_t load_be64(const std::byte* from) noexcept {
  return (std::uint64_t{load_be32(from)} << 32) | load_be32(from + 4);
}
constexpr void store_be64(std::byte* to, std::uint64_t number) noexcept {
  store_be32(to, static_cast<std::uint32_t>(number >> 32));
  store_be32(to + 4, static_cast<std::uint32_t>(number));
}

namespace core_detail {
// The bytes `at` to `at + width` of `bytes`, which must have them all.
template <class Byte>
constexpr Byte* checked_place(std::span<Byte> bytes, std::size_t at, std::size_t width) noexcept {
  VTR_ASSERT(at <= bytes.size() && width <= bytes.size() - at);
  return bytes.data() + at;
}
} // namespace core_detail

constexpr std::uint16_t load_be16(std::span<const std::byte> bytes, std::size_t at) noexcept {
  return load_be16(core_detail::checked_place(bytes, at, 2));
}
constexpr std::uint32_t load_be32(std::span<const std::byte> bytes, std::size_t at) noexcept {
  return load_be32(core_detail::checked_place(bytes, at, 4));
}
constexpr std::uint64_t load_be64(std::span<const std::byte> bytes, std::size_t at) noexcept {
  return load_be64(core_detail::checked_place(bytes, at, 8));
}
constexpr std::uint16_t load_le16(std::span<const std::byte> bytes, std::size_t at) noexcept {
  return load_le16(core_detail::checked_place(bytes, at, 2));
}
constexpr std::uint32_t load_le32(std::span<const std::byte> bytes, std::size_t at) noexcept {
  return load_le32(core_detail::checked_place(bytes, at, 4));
}
constexpr std::uint64_t load_le64(std::span<const std::byte> bytes, std::size_t at) noexcept {
  return load_le64(core_detail::checked_place(bytes, at, 8));
}
constexpr void store_be16(std::span<std::byte> bytes, std::size_t at,
                          std::uint16_t number) noexcept {
  store_be16(core_detail::checked_place(bytes, at, 2), number);
}
constexpr void store_be32(std::span<std::byte> bytes, std::size_t at,
                          std::uint32_t number) noexcept {
  store_be32(core_detail::checked_place(bytes, at, 4), number);
}
constexpr void store_be64(std::span<std::byte> bytes, std::size_t at,
                          std::uint64_t number) noexcept {
  store_be64(core_detail::checked_place(bytes, at, 8), number);
}
constexpr void store_le16(std::span<std::byte> bytes, std::size_t at,
                          std::uint16_t number) noexcept {
  store_le16(core_detail::checked_place(bytes, at, 2), number);
}
constexpr void store_le32(std::span<std::byte> bytes, std::size_t at,
                          std::uint32_t number) noexcept {
  store_le32(core_detail::checked_place(bytes, at, 4), number);
}
constexpr void store_le64(std::span<std::byte> bytes, std::size_t at,
                          std::uint64_t number) noexcept {
  store_le64(core_detail::checked_place(bytes, at, 8), number);
}

} // namespace vtr
