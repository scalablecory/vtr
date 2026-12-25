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
template <detail::builtin_signed T>
consteval UInt<Bits>::UInt(T constant) noexcept // NOLINT: implicit, as from unsigned
    : UInt(static_cast<typename detail::unsigned_of<T>::type>(constant)) {
  if (constant < 0)
    vtr::panic("wide: a negative constant for an unsigned number");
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

namespace detail {

// As many decimal digits as a limb holds.
inline constexpr unsigned group_digits = limb_bits == 64 ? 19 : 9;

// Divides the limbs by 10^group_digits, in place, and returns the rest. The same steps as
// divmod's for a divisor of one limb, without the code for longer ones.
template <std::size_t N>
constexpr limb take_group(std::array<limb, N>& limbs) noexcept {
  constexpr limb group =
      static_cast<limb>(limb_bits == 64 ? 10'000'000'000'000'000'000u : 1'000'000'000u);
  constexpr unsigned shift = static_cast<unsigned>(std::countl_zero(group));
  constexpr limb divisor = group << shift, inverse = reciprocal(divisor);
  limb rest = 0;
  for (std::size_t i = N; i-- > 0;) {
    // The rest so far and this limb, both times 2^shift, as the divisor is.
    limb high = rest, low = limbs[i];
    if constexpr (shift != 0) {
      high |= low >> (limb_bits - shift) % limb_bits; // % for GCC, which warns of shift 0
      low <<= shift;
    }
    limbs[i] = div_2by1(high, low, divisor, inverse, rest);
  }
  return rest >> shift;
}

} // namespace detail

template <std::size_t Bits>
constexpr char* to_chars(char* first, char* last, UInt<Bits> v) noexcept {
  constexpr unsigned group_digits = detail::group_digits;
  char digits[Bits / 3 + 2]{}; // filled from the end
  std::size_t at = sizeof digits;
  for (bool more = true; more;) {
    limb part = detail::take_group(v.w);
    more = !v.is_zero();
    for (unsigned i = 0; more ? i < group_digits : part != 0 || i == 0; ++i) {
      digits[--at] = static_cast<char>('0' + part % 10);
      part /= 10;
    }
  }
  if (static_cast<std::size_t>(last - first) < sizeof digits - at)
    return nullptr;
  while (at < sizeof digits)
    *first++ = digits[at++];
  return first;
}

namespace detail {

// `pattern` as a Number, if that has room for it. When `negative`, pattern is the two's
// complement of a number below 0.
template <class Number, std::size_t Bits>
constexpr std::optional<Number> fitting(const UInt<Bits>& pattern, bool negative) noexcept {
  using traits = integer_traits<Number>;
  if (negative && !traits::has_sign)
    return std::nullopt;
  if ((negative ? ~pattern : pattern).bit_width() > traits::bits - (traits::has_sign ? 1 : 0))
    return std::nullopt;
  // It fits: what is left is to fill the bits above the pattern's with its sign, or to cut
  // bits that say nothing.
  constexpr std::size_t enough = Bits > traits::bits ? Bits : (traits::bits + 63) / 64 * 64;
  UInt<enough> all(pattern);
  if (negative)
    all = Int<enough>(Int<Bits>(pattern)).u;
  if constexpr (builtin_unsigned<Number>) {
    Number number = 0;
    for (std::size_t i = 0; i * limb_bits < traits::bits; ++i)
      number = static_cast<Number>(number | static_cast<Number>(all.w[i]) << (i * limb_bits));
    return number;
  } else if constexpr (builtin_signed<Number>) {
    using bits = typename unsigned_of<Number>::type;
    bits number = 0;
    for (std::size_t i = 0; i * limb_bits < traits::bits; ++i)
      number = static_cast<bits>(number | static_cast<bits>(all.w[i]) << (i * limb_bits));
    return static_cast<Number>(number);
  } else {
    return Number(UInt<traits::bits>(all));
  }
}

} // namespace detail

template <detail::any_integer Number, std::size_t Bits>
constexpr std::optional<Number> to(const UInt<Bits>& value) noexcept {
  return detail::fitting<Number>(value, false);
}
template <detail::any_integer Number, std::size_t Bits>
constexpr std::optional<Number> to(const Int<Bits>& value) noexcept {
  return detail::fitting<Number>(value.u, value.negative());
}

} // namespace vtr::wide
