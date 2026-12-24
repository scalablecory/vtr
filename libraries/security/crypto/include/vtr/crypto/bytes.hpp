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
// Words where the address allows. Never inlined: a compiler unrolls the volatile stores into
// each of the many callers.
[[gnu::noinline]] inline void wipe(std::span<std::byte> s) noexcept {
  using word [[gnu::may_alias]] = std::size_t;
  std::byte* p = s.data();
  std::size_t left = s.size();
  const auto store_octet = [&] {
    *static_cast<volatile std::byte*>(p++) = std::byte{0};
    --left;
  };
  while (left != 0 && reinterpret_cast<std::uintptr_t>(p) % sizeof(word) != 0)
    store_octet();
  for (; left >= sizeof(word); left -= sizeof(word), p += sizeof(word))
    *reinterpret_cast<volatile word*>(p) = 0;
  while (left != 0)
    store_octet();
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
[[nodiscard]] inline bool equal(std::span<const std::byte> a,
                                std::span<const std::byte> b) noexcept {
  if (a.size() != b.size())
    return false;
  std::uint32_t d = 0;
  for (std::size_t i = 0; i < a.size(); ++i)
    d |= std::uint32_t(a[i] ^ b[i]);
  // (d - 1) >> 31 is 1 exactly when d == 0 (d < 256), without a branch on d.
  return ((d - 1) >> 31) & 1;
}

namespace detail {
// Whether writing `out` leaves `in` as it is. No bytes are nowhere.
[[nodiscard]] inline bool apart(std::span<const std::byte> in,
                                std::span<const std::byte> out) noexcept {
  const auto a = reinterpret_cast<std::uintptr_t>(in.data());
  const auto b = reinterpret_cast<std::uintptr_t>(out.data());
  // They share a byte when b lies between a - out.size() and a + in.size(), both excluded:
  // one comparison, as a number below that range wraps to a large one.
  return in.empty() || out.empty() || b - a + out.size() - 1 >= in.size() + out.size() - 1;
}
// Whether a cipher may write the result for `in` to `out`: the two begin together, or are
// apart.
[[nodiscard]] inline bool in_place_or_apart(std::span<const std::byte> in,
                                            std::span<const std::byte> out) noexcept {
  return in.data() == out.data() || apart(in, out);
}
} // namespace detail

} // namespace vtr::crypto
