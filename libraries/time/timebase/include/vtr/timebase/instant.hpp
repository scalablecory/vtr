// Device time (decision 0032): TAI as signed Q64.64 seconds since 1970-01-01 00:00:00 TAI
// (the PTP epoch). Resolution 2^-64 s (5.4e-20 s); range +/- 2.9e11 years. Exact
// arithmetic; conversions that cannot be exact round to nearest (ties away from zero) and
// say so.
#pragma once

#include <cstdint>
#include <vtr/wide/wide.hpp>

namespace vtr::timebase {

using q64 = wide::Int<128>; // Q64.64

namespace detail {
// round(n / d) for d > 0, ties away from zero.
template <std::size_t B>
constexpr wide::Int<B> div_nearest(const wide::Int<B>& n, const wide::Int<B>& d) noexcept {
  const wide::UInt<B> m = n.magnitude();
  const wide::UInt<B> dm = d.magnitude();
  wide::UInt<B> q, r;
  divmod(m, dm, q, r);
  if (r >= dm - r) // 2r >= d, without overflow
    ++q;
  return n.negative() ? -wide::Int<B>(q) : wide::Int<B>(q);
}
// round(n / 2^Bits), ties away from zero: div_nearest without the division.
template <std::size_t Bits, std::size_t B>
constexpr wide::Int<B> shift_nearest(const wide::Int<B>& n) noexcept {
  static_assert(Bits > 0 && Bits < B, "shift_nearest: 1 to B - 1 bits");
  // No carry is lost: a magnitude is at most 2^(B - 1) and the half at most 2^(B - 2).
  const wide::UInt<B> q = (n.magnitude() + (wide::UInt<B>(1u) << (Bits - 1))) >> Bits;
  return n.negative() ? -wide::Int<B>(q) : wide::Int<B>(q);
}
// floor(n / d) for d > 0. By 2^k it is `n >> k`.
template <std::size_t B>
constexpr wide::Int<B> div_floor(const wide::Int<B>& n, const wide::Int<B>& d) noexcept {
  wide::Int<B> q = n / d;
  if (n.negative() && !(q * d == n))
    q -= wide::Int<B>(1);
  return q;
}
} // namespace detail

// A span of time, Q64.64 seconds.
struct duration {
  q64 v;

  static constexpr duration seconds(std::int64_t s) noexcept { return {q64(s) << 64}; }
  // Rounded to the nearest 2^-64 s (error below 2.8e-20 s).
  static constexpr duration nanoseconds(std::int64_t ns) noexcept {
    return {detail::div_nearest(q64(ns) << 64, q64(1'000'000'000))};
  }
  // num / den seconds, rounded to nearest; den > 0.
  static constexpr duration ratio(std::int64_t num, std::int64_t den) noexcept {
    using W = wide::Int<192>;
    return {q64(detail::div_nearest(W(num) << 64, W(den)))};
  }
  static constexpr duration from_q64(const q64& raw) noexcept { return {raw}; }

  // Whole nanoseconds, rounded down / to nearest.
  [[nodiscard]] constexpr std::int64_t ns_floor() const noexcept {
    using W = wide::Int<192>;
    return ((W(v) * W(1'000'000'000)) >> 64).low64();
  }
  [[nodiscard]] constexpr std::int64_t ns_nearest() const noexcept {
    using W = wide::Int<192>;
    return detail::shift_nearest<64>(W(v) * W(1'000'000'000)).low64();
  }
  [[nodiscard]] constexpr double seconds_double() const noexcept { return v.to_double() * 0x1p-64; }

  friend constexpr duration operator+(duration a, duration b) noexcept { return {a.v + b.v}; }
  friend constexpr duration operator-(duration a, duration b) noexcept { return {a.v - b.v}; }
  constexpr duration operator-() const noexcept { return {-v}; }
  friend constexpr bool operator==(const duration&, const duration&) noexcept = default;
  friend constexpr auto operator<=>(const duration& a, const duration& b) noexcept {
    return a.v <=> b.v;
  }
};

// A point in TAI.
struct instant {
  q64 v; // seconds since 1970-01-01 00:00:00 TAI, Q64.64

  static constexpr instant from_seconds(std::int64_t s) noexcept { return {q64(s) << 64}; }
  static constexpr instant from_q64(const q64& raw) noexcept { return {raw}; }
  // Whole seconds (floor) and the fraction in 2^-64 s.
  [[nodiscard]] constexpr std::int64_t seconds() const noexcept { return (v >> 64).low64(); }
  [[nodiscard]] constexpr std::uint64_t fraction() const noexcept { return v.u.low64(); }

  friend constexpr instant operator+(instant t, duration d) noexcept { return {t.v + d.v}; }
  friend constexpr instant operator-(instant t, duration d) noexcept { return {t.v - d.v}; }
  friend constexpr duration operator-(instant a, instant b) noexcept { return {a.v - b.v}; }
  friend constexpr bool operator==(const instant&, const instant&) noexcept = default;
  friend constexpr auto operator<=>(const instant& a, const instant& b) noexcept {
    return a.v <=> b.v;
  }
};

// Days since 1970-01-01 of a proleptic Gregorian date (month 1..12, day 1..31), and back.
// Exact for any year an int64 count of days holds.
constexpr std::int64_t days_from_civil(std::int64_t y, unsigned m, unsigned d) noexcept {
  y -= m <= 2;
  const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
  const auto yoe = static_cast<std::uint64_t>(y - era * 400);               // [0, 399]
  const std::uint64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; // [0, 365]
  const std::uint64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;          // [0, 146096]
  return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

struct civil_date {
  std::int64_t year;
  unsigned month;
  unsigned day;
  friend constexpr bool operator==(const civil_date&, const civil_date&) noexcept = default;
};

constexpr civil_date civil_from_days(std::int64_t z) noexcept {
  z += 719468;
  const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const auto doe = static_cast<std::uint64_t>(z - era * 146097);
  const std::uint64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400;
  const std::uint64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const std::uint64_t mp = (5 * doy + 2) / 153;
  const auto d = static_cast<unsigned>(doy - (153 * mp + 2) / 5 + 1);
  const auto m = static_cast<unsigned>(mp < 10 ? mp + 3 : mp - 9);
  return {y + (m <= 2), m, d};
}

} // namespace vtr::timebase
