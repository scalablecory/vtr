// A TCP sequence number, `seq`. Included by <vtr/tcp/tcp.hpp>, which names the ABI namespace
// it lives in.
#pragma once

#include <cstdint>

#ifndef VTR_TCP_ABI
#error "include <vtr/tcp/tcp.hpp>, not this header"
#endif

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

// 32-bit sequence number with wrapping comparison (RFC 1982 style).
struct seq {
  std::uint32_t v = 0;
  friend constexpr seq operator+(seq a, std::uint32_t n) noexcept { return {a.v + n}; }
  friend constexpr seq operator-(seq a, std::uint32_t n) noexcept { return {a.v - n}; }
  friend constexpr std::int32_t operator-(seq a, seq b) noexcept {
    return static_cast<std::int32_t>(a.v - b.v);
  }
  friend constexpr bool operator==(seq a, seq b) noexcept = default;
  friend constexpr bool operator<(seq a, seq b) noexcept { return (a - b) < 0; }
  friend constexpr bool operator<=(seq a, seq b) noexcept { return (a - b) <= 0; }
  friend constexpr bool operator>(seq a, seq b) noexcept { return (a - b) > 0; }
  friend constexpr bool operator>=(seq a, seq b) noexcept { return (a - b) >= 0; }
  seq& operator+=(std::uint32_t n) noexcept {
    v += n;
    return *this;
  }
};
// a <= x < b, modulo 2^32.
constexpr bool in_range(seq x, seq a, seq b) noexcept { return a <= x && x < b; }

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
