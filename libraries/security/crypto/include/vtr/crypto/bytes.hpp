// Byte helpers shared by the primitives: big- and little-endian loads and stores, a wipe
// the compiler cannot drop, and a constant-time comparison (constant-time selection is
// detail/mp.hpp's select and table_select).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::crypto {

constexpr std::uint32_t load_be32(const std::byte* p) noexcept {
  return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
         std::uint32_t(p[3]);
}
constexpr std::uint64_t load_be64(const std::byte* p) noexcept {
  return (std::uint64_t(load_be32(p)) << 32) | load_be32(p + 4);
}
constexpr std::uint32_t load_le32(const std::byte* p) noexcept {
  return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
         (std::uint32_t(p[3]) << 24);
}
constexpr std::uint64_t load_le64(const std::byte* p) noexcept {
  return std::uint64_t(load_le32(p)) | (std::uint64_t(load_le32(p + 4)) << 32);
}
constexpr void store_be32(std::byte* p, std::uint32_t v) noexcept {
  p[0] = std::byte(v >> 24);
  p[1] = std::byte(v >> 16);
  p[2] = std::byte(v >> 8);
  p[3] = std::byte(v);
}
constexpr void store_be64(std::byte* p, std::uint64_t v) noexcept {
  store_be32(p, std::uint32_t(v >> 32));
  store_be32(p + 4, std::uint32_t(v));
}
constexpr void store_le32(std::byte* p, std::uint32_t v) noexcept {
  p[0] = std::byte(v);
  p[1] = std::byte(v >> 8);
  p[2] = std::byte(v >> 16);
  p[3] = std::byte(v >> 24);
}
constexpr void store_le64(std::byte* p, std::uint64_t v) noexcept {
  store_le32(p, std::uint32_t(v));
  store_le32(p + 4, std::uint32_t(v >> 32));
}

// Overwrites `s` with zeros through a volatile pointer, so the stores survive even when
// the object is about to die (a plain memset there is a dead store the optimizer drops).
inline void wipe(std::span<std::byte> s) noexcept {
  volatile std::byte* p = s.data();
  for (std::size_t i = 0; i < s.size(); ++i)
    p[i] = std::byte{0};
}
template <class T>
void wipe_object(T& t) noexcept {
  wipe(std::span<std::byte>(reinterpret_cast<std::byte*>(&t), sizeof t));
}
// Assigns a secret a function returned and wipes the returned object, which a plain
// assignment would leave on the stack. By reference: a parameter by value may be a copy.
template <class T>
void assign_secret(T& to, T&& from) noexcept {
  to = from;
  wipe_object(from);
}

// True when `a` and `b` hold the same bytes, in time that depends only on the length.
// Different lengths compare unequal (the lengths are public).
inline bool equal(std::span<const std::byte> a, std::span<const std::byte> b) noexcept {
  if (a.size() != b.size())
    return false;
  std::uint32_t d = 0;
  for (std::size_t i = 0; i < a.size(); ++i)
    d |= std::uint32_t(a[i] ^ b[i]);
  // (d - 1) >> 31 is 1 exactly when d == 0 (d < 256), without a branch on d.
  return ((d - 1) >> 31) & 1;
}

} // namespace vtr::crypto
