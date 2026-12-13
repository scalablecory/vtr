// Fixed-width multi-precision integers: UInt<Bits> and Int<Bits> (two's complement), for
// exact arithmetic wider than the machine word (time-stability sums, fixed-point time).
//
// Value types of Bits / limb_bits limbs, least significant first. Everything is constexpr,
// freestanding and allocation-free. The limb is the widest word the target multiplies
// natively into a double word: 64 bits where the compiler has unsigned __int128 (x86-64,
// AArch64, RISC-V 64), 32 bits elsewhere (Cortex-M, Xtensa). Define
// VTR_WIDE_LIMB_BITS=32 to force 32-bit limbs (the tests build both).
//
// Arithmetic wraps modulo 2^Bits, like the built-in unsigned types; add_overflow,
// sub_overflow and mul_overflow report what does not fit. Division never calls a
// compiler-rt helper (no __udivti3): quotient digits come from a 2-by-1 division with a
// precomputed reciprocal (Moller and Granlund, "Improved division by invariant integers",
// 2011) inside Knuth's algorithm D (TAOCP vol. 2, 4.3.1). Division by zero panics.
#pragma once

#include <array>
#include <bit>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

#include <vtr/core/panic.hpp>

namespace vtr::wide {

#if defined(__SIZEOF_INT128__) && (!defined(VTR_WIDE_LIMB_BITS) || VTR_WIDE_LIMB_BITS == 64)
using limb = std::uint64_t;
__extension__ using dlimb = unsigned __int128; // a product, never divided (no __udivti3)
#else
using limb = std::uint32_t;
using dlimb = std::uint64_t;
#endif
inline constexpr unsigned limb_bits = sizeof(limb) * 8;

template <std::size_t Bits>
class UInt;
template <std::size_t Bits>
class Int;

namespace detail {

constexpr limb add_carry(limb a, limb b, limb& carry) noexcept {
  const dlimb s = static_cast<dlimb>(a) + b + carry;
  carry = static_cast<limb>(s >> limb_bits);
  return static_cast<limb>(s);
}
constexpr limb sub_borrow(limb a, limb b, limb& borrow) noexcept {
  const dlimb d = static_cast<dlimb>(a) - b - borrow;
  borrow = static_cast<limb>(d >> limb_bits) & 1;
  return static_cast<limb>(d);
}

// Quotient of (u1:u0) / d for normalized d (top bit set) and u1 < d, by half-limb digits
// (Hacker's Delight divlu). Used once per divisor, to compute its reciprocal.
constexpr limb div_half_limbs(limb u1, limb u0, limb d) noexcept {
  constexpr unsigned h = limb_bits / 2;
  constexpr limb b = limb{1} << h;
  const limb dn1 = d >> h;
  const limb dn0 = d & (b - 1);
  const limb un1 = u0 >> h;
  const limb un0 = u0 & (b - 1);
  limb q1 = u1 / dn1;
  limb rhat = u1 - q1 * dn1;
  while (q1 >= b || q1 * dn0 > ((rhat << h) | un1)) {
    --q1;
    rhat += dn1;
    if (rhat >= b)
      break;
  }
  const limb un21 = (u1 << h) + un1 - q1 * d; // wraps correctly modulo 2^limb_bits
  limb q0 = un21 / dn1;
  rhat = un21 - q0 * dn1;
  while (q0 >= b || q0 * dn0 > ((rhat << h) | un0)) {
    --q0;
    rhat += dn1;
    if (rhat >= b)
      break;
  }
  return (q1 << h) + q0;
}

// floor((B^2 - 1) / d) - B for normalized d, B = 2^limb_bits.
constexpr limb reciprocal(limb d) noexcept { return div_half_limbs(~d, ~limb{0}, d); }

// Quotient and remainder of (u1:u0) / d, normalized d, u1 < d, v = reciprocal(d).
constexpr limb div_2by1(limb u1, limb u0, limb d, limb v, limb& r) noexcept {
  dlimb q = static_cast<dlimb>(v) * u1;
  q += (static_cast<dlimb>(u1) << limb_bits) | u0;
  limb q1 = static_cast<limb>(q >> limb_bits) + 1;
  const limb q0 = static_cast<limb>(q);
  limb rem = u0 - q1 * d;
  if (rem > q0) {
    --q1;
    rem += d;
  }
  if (rem >= d) {
    ++q1;
    rem -= d;
  }
  r = rem;
  return q1;
}

// Number of significant limbs (0 for zero).
template <std::size_t N>
constexpr std::size_t used(const std::array<limb, N>& a) noexcept {
  std::size_t n = N;
  while (n > 0 && a[n - 1] == 0)
    --n;
  return n;
}

// q = u / v, r = u % v, all N limbs; v nonzero. Knuth algorithm D.
template <std::size_t N>
constexpr void divmod(const std::array<limb, N>& u, const std::array<limb, N>& v,
                      std::array<limb, N>& q, std::array<limb, N>& r) noexcept {
  q = {};
  r = {};
  const std::size_t n = used(v);
  const std::size_t m = used(u);
  if (n == 0)
    vtr::panic("wide: division by zero");
  if (m < n) {
    r = u;
    return;
  }
  const unsigned s = static_cast<unsigned>(std::countl_zero(v[n - 1]));
  if (n == 1) {
    const limb d = v[0] << s;
    const limb inv = reciprocal(d);
    limb rem = s ? u[m - 1] >> (limb_bits - s) : 0;
    for (std::size_t i = m; i-- > 0;) {
      const limb lo = s ? (u[i] << s) | (i ? u[i - 1] >> (limb_bits - s) : 0) : u[i];
      q[i] = div_2by1(rem, lo, d, inv, rem);
    }
    r[0] = rem >> s;
    return;
  }
  // Normalize: shift so the divisor's top limb has its top bit set.
  std::array<limb, N> vn{};
  std::array<limb, N + 1> un{};
  for (std::size_t i = n; i-- > 0;)
    vn[i] = s ? (v[i] << s) | (i ? v[i - 1] >> (limb_bits - s) : 0) : v[i];
  un[m] = s ? u[m - 1] >> (limb_bits - s) : 0;
  for (std::size_t i = m; i-- > 0;)
    un[i] = s ? (u[i] << s) | (i ? u[i - 1] >> (limb_bits - s) : 0) : u[i];
  const limb d1 = vn[n - 1];
  const limb d0 = vn[n - 2];
  const limb inv = reciprocal(d1);
  for (std::size_t j = m - n + 1; j-- > 0;) {
    // Estimate the quotient digit from the top two limbs, then correct it with the next.
    limb qhat;
    limb rhat;
    bool rhat_overflow = false;
    if (un[j + n] >= d1) { // only equality is possible
      qhat = ~limb{0};
      const dlimb t = static_cast<dlimb>(un[j + n - 1]) + d1;
      rhat = static_cast<limb>(t);
      rhat_overflow = (t >> limb_bits) != 0;
    } else {
      qhat = div_2by1(un[j + n], un[j + n - 1], d1, inv, rhat);
    }
    while (!rhat_overflow && static_cast<dlimb>(qhat) * d0 >
                                 ((static_cast<dlimb>(rhat) << limb_bits) | un[j + n - 2])) {
      --qhat;
      const dlimb t = static_cast<dlimb>(rhat) + d1;
      rhat = static_cast<limb>(t);
      rhat_overflow = (t >> limb_bits) != 0;
    }
    // Multiply and subtract.
    limb mul_carry = 0;
    limb borrow = 0;
    for (std::size_t i = 0; i < n; ++i) {
      const dlimb p = static_cast<dlimb>(qhat) * vn[i] + mul_carry;
      mul_carry = static_cast<limb>(p >> limb_bits);
      un[i + j] = sub_borrow(un[i + j], static_cast<limb>(p), borrow);
    }
    un[j + n] = sub_borrow(un[j + n], mul_carry, borrow);
    if (borrow) { // qhat was one too large (probability about 2/B): add back
      --qhat;
      limb carry = 0;
      for (std::size_t i = 0; i < n; ++i)
        un[i + j] = add_carry(un[i + j], vn[i], carry);
      un[j + n] += carry;
    }
    q[j] = qhat;
  }
  for (std::size_t i = 0; i < n; ++i)
    r[i] = s ? (un[i] >> s) | (un[i + 1] << (limb_bits - s)) : un[i];
}

// d * 2^e by exact power-of-two steps (no <cmath> in freestanding builds).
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

// An unsigned Bits-bit integer (Bits a multiple of 64) with the built-in unsigned types'
// wrapping arithmetic; the contract is at the top of this file.
template <std::size_t Bits>
class UInt {
  static_assert(Bits > 0 && Bits % 64 == 0, "wide: Bits must be a positive multiple of 64");

public:
  static constexpr std::size_t bits = Bits;
  static constexpr std::size_t limbs = Bits / limb_bits;
  std::array<limb, limbs> w{}; // least significant limb first

  constexpr UInt() noexcept = default;
  template <std::unsigned_integral T>
  constexpr UInt(T v) noexcept { // NOLINT: implicit from built-in unsigned, like widening
    if constexpr (sizeof(T) <= sizeof(limb)) {
      w[0] = static_cast<limb>(v);
    } else {
      for (std::size_t i = 0; i < limbs && i * limb_bits < sizeof(T) * 8; ++i)
        w[i] = static_cast<limb>(static_cast<std::uint64_t>(v) >> (i * limb_bits));
    }
  }
  // Zero-extends or truncates.
  template <std::size_t B2>
  constexpr explicit UInt(const UInt<B2>& o) noexcept {
    for (std::size_t i = 0; i < limbs && i < UInt<B2>::limbs; ++i)
      w[i] = o.w[i];
  }

  static constexpr UInt max() noexcept {
    UInt r;
    for (auto& l : r.w)
      l = ~limb{0};
    return r;
  }

  // Parses decimal digits (constexpr literals in tests and tables); wraps on overflow.
  // Characters other than digits are skipped, not refused; s is NUL-terminated.
  static constexpr UInt from_decimal(const char* s) noexcept {
    UInt r;
    for (; *s; ++s)
      if (*s >= '0' && *s <= '9')
        r = r * UInt(10u) + UInt(static_cast<unsigned>(*s - '0'));
    return r;
  }

  // The low 64 bits.
  [[nodiscard]] constexpr std::uint64_t low64() const noexcept {
    if constexpr (limb_bits == 64)
      return w[0];
    else
      return w[0] | (static_cast<std::uint64_t>(w[1]) << 32);
  }
  [[nodiscard]] constexpr bool is_zero() const noexcept {
    for (auto l : w)
      if (l)
        return false;
    return true;
  }
  constexpr explicit operator bool() const noexcept { return !is_zero(); }
  // Bits needed to hold the value (0 for zero), as std::bit_width.
  [[nodiscard]] constexpr std::size_t bit_width() const noexcept {
    const std::size_t n = detail::used(w);
    return n == 0 ? 0 : (n - 1) * limb_bits + static_cast<std::size_t>(std::bit_width(w[n - 1]));
  }
  // Bit i, counted from the least significant; i must be below Bits (not checked).
  [[nodiscard]] constexpr bool bit(std::size_t i) const noexcept {
    return (w[i / limb_bits] >> (i % limb_bits)) & 1;
  }
  // Correctly rounded (to nearest, ties to even); infinity above the double range.
  [[nodiscard]] constexpr double to_double() const noexcept {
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

  friend constexpr bool operator==(const UInt&, const UInt&) noexcept = default;
  friend constexpr std::strong_ordering operator<=>(const UInt& a, const UInt& b) noexcept {
    for (std::size_t i = limbs; i-- > 0;)
      if (a.w[i] != b.w[i])
        return a.w[i] <=> b.w[i];
    return std::strong_ordering::equal;
  }

  // Returns true on carry out of the top bit.
  friend constexpr bool add_overflow(const UInt& a, const UInt& b, UInt& r) noexcept {
    limb c = 0;
    for (std::size_t i = 0; i < limbs; ++i)
      r.w[i] = detail::add_carry(a.w[i], b.w[i], c);
    return c != 0;
  }
  // Returns true on borrow (b > a).
  friend constexpr bool sub_overflow(const UInt& a, const UInt& b, UInt& r) noexcept {
    limb br = 0;
    for (std::size_t i = 0; i < limbs; ++i)
      r.w[i] = detail::sub_borrow(a.w[i], b.w[i], br);
    return br != 0;
  }
  // Returns true when the full product does not fit.
  friend constexpr bool mul_overflow(const UInt& a, const UInt& b, UInt& r) noexcept {
    const auto full = mul_full(a, b);
    r = UInt(full);
    for (std::size_t i = limbs; i < 2 * limbs; ++i)
      if (full.w[i])
        return true;
    return false;
  }

  friend constexpr UInt operator+(const UInt& a, const UInt& b) noexcept {
    UInt r;
    static_cast<void>(add_overflow(a, b, r));
    return r;
  }
  friend constexpr UInt operator-(const UInt& a, const UInt& b) noexcept {
    UInt r;
    static_cast<void>(sub_overflow(a, b, r));
    return r;
  }
  constexpr UInt operator-() const noexcept { return UInt{} - *this; }
  constexpr UInt operator~() const noexcept {
    UInt r;
    for (std::size_t i = 0; i < limbs; ++i)
      r.w[i] = ~w[i];
    return r;
  }
  // Truncated product (the low Bits of the full product).
  friend constexpr UInt operator*(const UInt& a, const UInt& b) noexcept {
    UInt r;
    for (std::size_t i = 0; i < limbs; ++i) {
      if (a.w[i] == 0)
        continue;
      limb carry = 0;
      for (std::size_t j = 0; i + j < limbs; ++j) {
        const dlimb p = static_cast<dlimb>(a.w[i]) * b.w[j] + r.w[i + j] + carry;
        r.w[i + j] = static_cast<limb>(p);
        carry = static_cast<limb>(p >> limb_bits);
      }
    }
    return r;
  }
  // Floor division and remainder; a zero divisor panics.
  friend constexpr UInt operator/(const UInt& a, const UInt& b) noexcept {
    UInt q, r;
    detail::divmod(a.w, b.w, q.w, r.w);
    return q;
  }
  friend constexpr UInt operator%(const UInt& a, const UInt& b) noexcept {
    UInt q, r;
    detail::divmod(a.w, b.w, q.w, r.w);
    return r;
  }
  // Both at once: q = a / b, r = a % b.
  friend constexpr void divmod(const UInt& a, const UInt& b, UInt& q, UInt& r) noexcept {
    detail::divmod(a.w, b.w, q.w, r.w);
  }
  friend constexpr UInt operator&(const UInt& a, const UInt& b) noexcept {
    UInt r;
    for (std::size_t i = 0; i < limbs; ++i)
      r.w[i] = a.w[i] & b.w[i];
    return r;
  }
  friend constexpr UInt operator|(const UInt& a, const UInt& b) noexcept {
    UInt r;
    for (std::size_t i = 0; i < limbs; ++i)
      r.w[i] = a.w[i] | b.w[i];
    return r;
  }
  friend constexpr UInt operator^(const UInt& a, const UInt& b) noexcept {
    UInt r;
    for (std::size_t i = 0; i < limbs; ++i)
      r.w[i] = a.w[i] ^ b.w[i];
    return r;
  }
  // Shifts of Bits or more give zero.
  friend constexpr UInt operator<<(const UInt& a, std::size_t s) noexcept {
    UInt r;
    if (s >= Bits)
      return r;
    const std::size_t ls = s / limb_bits;
    const unsigned bs = static_cast<unsigned>(s % limb_bits);
    for (std::size_t i = limbs; i-- > ls;) {
      r.w[i] = a.w[i - ls] << bs;
      if (bs && i > ls)
        r.w[i] |= a.w[i - ls - 1] >> (limb_bits - bs);
    }
    return r;
  }
  friend constexpr UInt operator>>(const UInt& a, std::size_t s) noexcept {
    UInt r;
    if (s >= Bits)
      return r;
    const std::size_t ls = s / limb_bits;
    const unsigned bs = static_cast<unsigned>(s % limb_bits);
    for (std::size_t i = 0; i + ls < limbs; ++i) {
      r.w[i] = a.w[i + ls] >> bs;
      if (bs && i + ls + 1 < limbs)
        r.w[i] |= a.w[i + ls + 1] << (limb_bits - bs);
    }
    return r;
  }

  constexpr UInt& operator+=(const UInt& o) noexcept { return *this = *this + o; }
  constexpr UInt& operator-=(const UInt& o) noexcept { return *this = *this - o; }
  constexpr UInt& operator*=(const UInt& o) noexcept { return *this = *this * o; }
  constexpr UInt& operator/=(const UInt& o) noexcept { return *this = *this / o; }
  constexpr UInt& operator%=(const UInt& o) noexcept { return *this = *this % o; }
  constexpr UInt& operator<<=(std::size_t s) noexcept { return *this = *this << s; }
  constexpr UInt& operator>>=(std::size_t s) noexcept { return *this = *this >> s; }
  constexpr UInt& operator&=(const UInt& o) noexcept { return *this = *this & o; }
  constexpr UInt& operator|=(const UInt& o) noexcept { return *this = *this | o; }
  constexpr UInt& operator++() noexcept { return *this += UInt(1u); }
  constexpr UInt& operator--() noexcept { return *this -= UInt(1u); }
};

// The full product of an A-bit and a B-bit value, A + B bits wide.
template <std::size_t A, std::size_t B>
constexpr UInt<A + B> mul_full(const UInt<A>& a, const UInt<B>& b) noexcept {
  UInt<A + B> r;
  for (std::size_t i = 0; i < UInt<A>::limbs; ++i) {
    if (a.w[i] == 0)
      continue;
    limb carry = 0;
    for (std::size_t j = 0; j < UInt<B>::limbs; ++j) {
      const dlimb p = static_cast<dlimb>(a.w[i]) * b.w[j] + r.w[i + j] + carry;
      r.w[i + j] = static_cast<limb>(p);
      carry = static_cast<limb>(p >> limb_bits);
    }
    r.w[i + UInt<B>::limbs] = carry;
  }
  return r;
}

// floor(sqrt(n)).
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

// Decimal digits into [first, last); returns one past the last written, or nullptr when
// the range is too small. No terminator.
template <std::size_t Bits>
constexpr char* to_chars(char* first, char* last, UInt<Bits> v) noexcept {
  char tmp[Bits / 3 + 2]{};
  std::size_t n = 0;
  const UInt<Bits> ten(10u);
  do {
    UInt<Bits> q, r;
    divmod(v, ten, q, r);
    tmp[n++] = static_cast<char>('0' + r.low64());
    v = q;
  } while (!v.is_zero());
  if (static_cast<std::size_t>(last - first) < n)
    return nullptr;
  while (n > 0)
    *first++ = tmp[--n];
  return first;
}

// A signed Bits-bit two's complement integer over UInt<Bits>; it wraps like UInt (unlike the
// built-in signed types, overflow is defined).
template <std::size_t Bits>
class Int {
public:
  static constexpr std::size_t bits = Bits;
  UInt<Bits> u; // the two's complement bit pattern

  constexpr Int() noexcept = default;
  template <std::integral T>
  constexpr Int(T v) noexcept { // NOLINT: implicit from built-in integers, like widening
    if constexpr (std::is_signed_v<T>) {
      const auto mag = static_cast<std::make_unsigned_t<T>>(v < 0 ? -(v + 1) : v);
      u = UInt<Bits>(mag);
      if (v < 0)
        u = ~u; // -(mag + 1) == ~mag
    } else {
      u = UInt<Bits>(v);
    }
  }
  // Sign-extends or truncates.
  template <std::size_t B2>
  constexpr explicit Int(const Int<B2>& o) noexcept : u(o.u) {
    if constexpr (B2 < Bits)
      if (o.negative())
        for (std::size_t i = UInt<B2>::limbs; i < UInt<Bits>::limbs; ++i)
          u.w[i] = ~limb{0};
  }
  // Reinterprets the bit pattern (the value when it is below 2^(Bits-1)).
  constexpr explicit Int(const UInt<Bits>& bits_) noexcept : u(bits_) {}

  static constexpr Int max() noexcept { return Int(UInt<Bits>::max() >> 1); }
  static constexpr Int min() noexcept { return Int(UInt<Bits>(1u) << (Bits - 1)); }
  // An optional leading '-' then UInt::from_decimal's digits.
  static constexpr Int from_decimal(const char* s) noexcept {
    const bool neg = *s == '-';
    Int r(UInt<Bits>::from_decimal(neg ? s + 1 : s));
    return neg ? -r : r;
  }

  [[nodiscard]] constexpr bool negative() const noexcept { return u.bit(Bits - 1); }
  [[nodiscard]] constexpr int sign() const noexcept {
    return negative() ? -1 : (u.is_zero() ? 0 : 1);
  }
  [[nodiscard]] constexpr bool is_zero() const noexcept { return u.is_zero(); }
  // |v| as unsigned (min() maps to 2^(Bits-1), which UInt holds).
  [[nodiscard]] constexpr UInt<Bits> magnitude() const noexcept { return negative() ? -u : u; }
  // The low 64 bits as a signed value (truncates; the value when it fits in int64_t).
  [[nodiscard]] constexpr std::int64_t low64() const noexcept {
    return static_cast<std::int64_t>(u.low64());
  }
  [[nodiscard]] constexpr double to_double() const noexcept {
    const double m = magnitude().to_double();
    return negative() ? -m : m;
  }

  friend constexpr bool operator==(const Int&, const Int&) noexcept = default;
  friend constexpr std::strong_ordering operator<=>(const Int& a, const Int& b) noexcept {
    if (a.negative() != b.negative())
      return a.negative() ? std::strong_ordering::less : std::strong_ordering::greater;
    return a.u <=> b.u; // same sign: two's complement order matches unsigned order
  }

  // Each returns true when the exact result does not fit in Bits.
  friend constexpr bool add_overflow(const Int& a, const Int& b, Int& r) noexcept {
    r.u = a.u + b.u;
    return a.negative() == b.negative() && r.negative() != a.negative();
  }
  friend constexpr bool sub_overflow(const Int& a, const Int& b, Int& r) noexcept {
    r.u = a.u - b.u;
    return a.negative() != b.negative() && r.negative() != a.negative();
  }
  friend constexpr bool mul_overflow(const Int& a, const Int& b, Int& r) noexcept {
    UInt<Bits> m;
    const bool neg = a.negative() != b.negative();
    const bool wrapped = mul_overflow(a.magnitude(), b.magnitude(), m);
    r.u = neg ? -m : m;
    const UInt<Bits> limit = UInt<Bits>(1u) << (Bits - 1); // |min()|
    return wrapped || (neg ? m > limit : m >= limit);
  }

  friend constexpr Int operator+(const Int& a, const Int& b) noexcept { return Int(a.u + b.u); }
  friend constexpr Int operator-(const Int& a, const Int& b) noexcept { return Int(a.u - b.u); }
  constexpr Int operator-() const noexcept { return Int(-u); }
  friend constexpr Int operator*(const Int& a, const Int& b) noexcept { return Int(a.u * b.u); }
  // Truncates toward zero, like the built-in types; the remainder has the dividend's sign.
  friend constexpr Int operator/(const Int& a, const Int& b) noexcept {
    const UInt<Bits> q = a.magnitude() / b.magnitude();
    return Int(a.negative() != b.negative() ? -q : q);
  }
  friend constexpr Int operator%(const Int& a, const Int& b) noexcept {
    const UInt<Bits> r = a.magnitude() % b.magnitude();
    return Int(a.negative() ? -r : r);
  }
  // Arithmetic shift right (rounds toward negative infinity).
  friend constexpr Int operator>>(const Int& a, std::size_t s) noexcept {
    if (!a.negative())
      return Int(a.u >> s);
    return Int(~(~a.u >> s));
  }
  friend constexpr Int operator<<(const Int& a, std::size_t s) noexcept { return Int(a.u << s); }

  constexpr Int& operator+=(const Int& o) noexcept { return *this = *this + o; }
  constexpr Int& operator-=(const Int& o) noexcept { return *this = *this - o; }
  constexpr Int& operator*=(const Int& o) noexcept { return *this = *this * o; }
  constexpr Int& operator/=(const Int& o) noexcept { return *this = *this / o; }
};

// Full signed product, A + B bits wide (never overflows).
template <std::size_t A, std::size_t B>
constexpr Int<A + B> mul_full(const Int<A>& a, const Int<B>& b) noexcept {
  const UInt<A + B> m = mul_full(a.magnitude(), b.magnitude());
  return Int<A + B>(a.negative() != b.negative() ? -m : m);
}

// The square of a signed value, as a magnitude twice as wide.
template <std::size_t B>
constexpr UInt<2 * B> square(const Int<B>& a) noexcept {
  const UInt<B> m = a.magnitude();
  return mul_full(m, m);
}

template <std::size_t Bits>
constexpr char* to_chars(char* first, char* last, const Int<Bits>& v) noexcept {
  if (v.negative()) {
    if (first == last)
      return nullptr;
    *first++ = '-';
  }
  return to_chars(first, last, v.magnitude());
}

using uint128 = UInt<128>;
using uint256 = UInt<256>;
using int128 = Int<128>;
using int256 = Int<256>;

} // namespace vtr::wide
