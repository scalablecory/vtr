// Generic exact conversions between device time and the fixed-point and wrapped forms
// that time protocols use; the protocol formats themselves (NTP's 32.32 and date format,
// PTP's timestamp and correction field) belong to the protocol libraries, built on these.
//
//   to_binary_fixed<F> / from_binary_fixed<F>
//       Q64.64 to a signed value in units of 2^-F s (F <= 64), rounded to nearest, and
//       back (exact). NTP's 32.32 timestamp is to_binary_fixed<32> of seconds since its
//       epoch; its 16.16 short format is to_binary_fixed<16>.
//   split_decimal / join_decimal
//       seconds, decimal units (units_per_second, for example 1e9 for nanoseconds) and a
//       binary remainder of each unit (2^-sub_bits units, for example 16 bits: PTP's
//       correction field), rounded to nearest with the carries; and back to within half a
//       2^-64 s.
//   to_scaled / from_scaled
//       a duration as a signed count of 2^-sub_bits units (PTP's TimeInterval: scaled
//       nanoseconds), saturating.
//   unwrap
//       the integer congruent to a truncated value modulo 2^bits nearest a pivot (NTP
//       eras from a 32-bit seconds field, GNSS week rollovers).
#pragma once

#include <cstdint>
#include <expected>

#include <vtr/timebase/instant.hpp>

namespace vtr::timebase {

template <unsigned F>
constexpr wide::Int<128> to_binary_fixed(const q64& v) noexcept {
  static_assert(F <= 64, "to_binary_fixed: at most 64 fraction bits");
  if constexpr (F == 64)
    return v;
  else
    return detail::div_nearest(v, q64(1) << (64 - F));
}

template <unsigned F>
constexpr q64 from_binary_fixed(const wide::Int<128>& x) noexcept {
  static_assert(F <= 64, "from_binary_fixed: at most 64 fraction bits");
  return x << (64 - F);
}

struct decimal_parts {
  std::int64_t seconds = 0;
  std::uint64_t units = 0; // [0, units_per_second)
  std::uint64_t sub = 0;   // [0, 2^sub_bits)
  friend constexpr bool operator==(const decimal_parts&, const decimal_parts&) noexcept = default;
};

// v = seconds + (units + sub 2^-sub_bits) / units_per_second, to within half a sub-unit.
// units_per_second * 2^sub_bits must be below 2^63.
constexpr decimal_parts split_decimal(const q64& v, std::uint64_t units_per_second,
                                      unsigned sub_bits) noexcept {
  using W = wide::Int<256>;
  const std::int64_t s = (v >> 64).low64(); // floor
  const W frac(wide::UInt<256>(v.u.low64()));
  const W per_sec = W(units_per_second) << sub_bits; // sub-units per second
  W total = detail::div_nearest(frac * per_sec, W(1) << 64);
  std::int64_t sec = s;
  if (total >= per_sec) { // rounded up to the next second
    total -= per_sec;
    ++sec;
  }
  const std::uint64_t t = static_cast<std::uint64_t>(total.low64());
  return {sec, t >> sub_bits, t & ((std::uint64_t{1} << sub_bits) - 1)};
}

// The inverse; units and sub may be any sign or size (a correction added to a timestamp).
constexpr q64 join_decimal(std::int64_t seconds, std::int64_t units, std::int64_t sub,
                           std::uint64_t units_per_second, unsigned sub_bits) noexcept {
  using W = wide::Int<256>;
  const W subunits = W(units) * (W(1) << sub_bits) + W(sub);
  const W frac = detail::div_nearest(subunits << 64, W(units_per_second) << sub_bits);
  return (q64(seconds) << 64) + q64(frac);
}

// A duration as a signed count of 2^-sub_bits units of 1/units_per_second s, rounded to
// nearest, saturating at the int64 range.
constexpr std::int64_t to_scaled(const duration& d, std::uint64_t units_per_second,
                                 unsigned sub_bits) noexcept {
  using W = wide::Int<256>;
  const W v = detail::div_nearest(W(d.v) * (W(units_per_second) << sub_bits), W(1) << 64);
  if (v > W(INT64_MAX))
    return INT64_MAX;
  if (v < W(INT64_MIN))
    return INT64_MIN;
  return v.low64();
}

constexpr duration from_scaled(std::int64_t scaled, std::uint64_t units_per_second,
                               unsigned sub_bits) noexcept {
  using W = wide::Int<256>;
  return duration::from_q64(
      q64(detail::div_nearest(W(scaled) << 64, W(units_per_second) << sub_bits)));
}

// The integer congruent to `truncated` modulo 2^bits that is nearest to pivot (ties to
// the later one). bits in [1, 62].
constexpr std::int64_t unwrap(std::uint64_t truncated, unsigned bits, std::int64_t pivot) noexcept {
  const std::int64_t mod = std::int64_t{1} << bits;
  const std::int64_t low =
      static_cast<std::int64_t>(truncated & static_cast<std::uint64_t>(mod - 1));
  const std::int64_t pmod = ((pivot % mod) + mod) % mod;
  std::int64_t w = pivot - pmod + low;
  if (w - pivot > mod / 2)
    w -= mod;
  else if (pivot - w >= mod / 2)
    w += mod;
  return w;
}

} // namespace vtr::timebase
