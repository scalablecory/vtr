// The bodies of wide.hpp's functions. Their declarations and contracts are in
// `../wide.hpp`, which includes this file at its end; included first, it includes
// wide.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/wide/wide.hpp> // IWYU pragma: keep

namespace vtr::wide {

namespace detail {

constexpr double scale2(double d, int e) noexcept {
  for (; e >= 64; e -= 64)
    d *= 18446744073709551616.0;
  for (; e > 0; --e)
    d *= 2.0;
  for (; e <= -64; e += 64)
    d /= 18446744073709551616.0;
  for (; e < 0; ++e)
    d /= 2.0;
  return d;
}

} // namespace detail

} // namespace vtr::wide

namespace vtr::wide {

template <std::size_t Bits>
constexpr double UInt<Bits>::to_double() const noexcept {
  const std::size_t bw = bit_width();
  if (bw <= 64)
    return static_cast<double>(low64());
  // The top 64 bits, with every bit below them folded into bit 0: that bit lies below
  // the rounding position, so the one rounding (uint64 to double) is the correct one.
  const std::size_t shift = bw - 64;
  const bool sticky = !(*this & ((UInt(1u) << shift) - UInt(1u))).is_zero();
  const std::uint64_t top = (*this >> shift).low64() | (sticky ? 1u : 0u);
  return detail::scale2(static_cast<double>(top), static_cast<int>(shift));
}

template <std::size_t Bits>
constexpr UInt<Bits> isqrt(const UInt<Bits>& n) noexcept {
  if (n.is_zero())
    return n;
  // Newton from above: x0 = 2^ceil(bit_width / 2) >= sqrt(n); decreases to the floor.
  UInt<Bits> x = UInt<Bits>(1u) << ((n.bit_width() + 1) / 2);
  for (;;) {
    const UInt<Bits> y = (x + n / x) >> 1;
    if (y >= x)
      return x;
    x = y;
  }
}

template <std::size_t Bits>
template <detail::builtin_integer T>
constexpr Int<Bits>::Int(T v) noexcept { // NOLINT: implicit from built-in integers, like widening
  if constexpr (detail::builtin_signed<T>) {
    const auto mag = static_cast<typename detail::unsigned_of<T>::type>(v < 0 ? -(v + 1) : v);
    u = UInt<Bits>(mag);
    if (v < 0)
      u = ~u; // -(mag + 1) == ~mag
  } else {
    u = UInt<Bits>(v);
  }
}

} // namespace vtr::wide
