// Relating clock domains exactly.
//
//   counter_extender<Bits>  widens a wrapping hardware counter (capture timer, PHC
//                           subsecond register) to 64 bits; correct while successive
//                           reads are less than half a wrap apart
//   wrap_diff<Bits>         the signed difference of two wrapping readings
//   counter_map             counts -> instant: t = t0 + (n - n0) * period, the period in
//                           Q0.128 seconds per count (error below 3e-39 s per count:
//                           6e-27 s over 1e12 counts, for example an hour at 240 MHz),
//                           rounded once to 2^-64 s; inverse() gives the count and its
//                           2^-64 fraction for a target time (scheduling an output
//                           compare, a PPS edge). Changing the period at a count keeps
//                           the mapped time continuous there: this is the NCO model.
//   rate_map                instant -> instant with a fractional frequency offset y
//                           (Q.96 signed): t' = t0' + (t - t0)(1 + y); composes and inverts
//   slew                    removes a time offset at a bounded rate: t + c(t), with c
//                           ramping at most r per second to the full offset, so the
//                           corrected time never steps or runs backwards (r < 1)
#pragma once

#include <cstdint>

#include <vtr/core/panic.hpp>
#include <vtr/timebase/instant.hpp>

namespace vtr::timebase {

template <unsigned Bits>
class counter_extender {
  static_assert(Bits >= 2 && Bits <= 63, "counter_extender: 2 to 63 bits");

public:
  static constexpr std::uint64_t mask = (std::uint64_t{1} << Bits) - 1;

  // The extended value of a new reading. The first reading sets the starting value.
  constexpr std::int64_t update(std::uint64_t raw) noexcept {
    raw &= mask;
    if (!started_) {
      started_ = true;
      value_ = static_cast<std::int64_t>(raw);
    } else {
      value_ += wrap_diff(raw, static_cast<std::uint64_t>(value_) & mask);
    }
    return value_;
  }
  // The extended value a reading would have relative to the last one, without updating
  // (for an event captured before the last read).
  [[nodiscard]] constexpr std::int64_t extend(std::uint64_t raw) const noexcept {
    return value_ + wrap_diff(raw & mask, static_cast<std::uint64_t>(value_) & mask);
  }
  [[nodiscard]] constexpr std::int64_t value() const noexcept { return value_; }

  // a - b for readings of a Bits-wide counter, in (-2^(Bits-1), 2^(Bits-1)].
  static constexpr std::int64_t wrap_diff(std::uint64_t a, std::uint64_t b) noexcept {
    std::uint64_t d = (a - b) & mask;
    if (d > (mask >> 1) + 1)
      return static_cast<std::int64_t>(d) - static_cast<std::int64_t>(mask) - 1;
    return static_cast<std::int64_t>(d);
  }

private:
  std::int64_t value_ = 0;
  bool started_ = false;
};

// Seconds per count as Q0.128.
using period128 = wide::UInt<128>;

// num / den seconds per count (a counter at den / num Hz), rounded to nearest. num < den.
constexpr period128 period_from_ratio(std::uint64_t num, std::uint64_t den) noexcept {
  using U = wide::UInt<256>;
  const U n = U(num) << 128;
  const U d(den);
  U q = n / d;
  if (n % d >= d - n % d)
    ++q;
  return period128(q);
}
// 1 / hz seconds per count.
constexpr period128 period_from_hz(std::uint64_t hz) noexcept { return period_from_ratio(1, hz); }

struct count_and_fraction {
  std::int64_t count;
  std::uint64_t fraction; // of a count, 2^-64
  friend constexpr bool operator==(const count_and_fraction&,
                                   const count_and_fraction&) noexcept = default;
};

class counter_map {
public:
  constexpr counter_map() noexcept = default;
  constexpr counter_map(std::int64_t base_count, instant base_time, period128 period) noexcept
      : n0_(base_count), t0_(base_time), period_(period) {
    VTR_ASSERT(!period.is_zero());
  }

  [[nodiscard]] constexpr instant apply(std::int64_t count) const noexcept {
    using W = wide::Int<256>;
    const W prod = W(count - n0_) * W(wide::UInt<256>(period_)); // seconds * 2^128
    return t0_ + duration::from_q64(q64(detail::div_nearest(prod, W(1) << 64)));
  }

  // The count at which time t falls: the largest count with apply(count) <= t (so
  // inverse(apply(n)).count == n), and the fraction of a count past it in 2^-64, from the
  // exact real count rounded down. apply() rounds to 2^-64 s, so the real count can sit
  // just across an integer from that count (within half a 2^-64 s, plus the period's
  // error): the fraction is then clamped to that count (0, or 2^64 - 1).
  [[nodiscard]] constexpr count_and_fraction inverse(instant t) const noexcept {
    using W = wide::Int<256>;
    const W num = W((t - t0_).v) << 128;                             // seconds * 2^192
    const W q = detail::div_floor(num, W(wide::UInt<256>(period_))); // counts * 2^64
    const W whole = detail::div_floor(q, W(1) << 64);
    const std::int64_t n = n0_ + whole.low64();
    // A count is far longer than 2^-64 s, so the floor is off by at most one.
    if (apply(n + 1) <= t)
      return {n + 1, 0};
    if (apply(n) > t)
      return {n - 1, ~std::uint64_t{0}};
    return {n, (q - (whole << 64)).u.low64()};
  }

  // A new period from `count` on, the mapped time continuous at that count (to 2^-64 s):
  // phase-continuous frequency change, as an NCO does.
  constexpr void set_period(std::int64_t count, period128 period) noexcept {
    VTR_ASSERT(!period.is_zero());
    t0_ = apply(count);
    n0_ = count;
    period_ = period;
  }
  // Steps the mapped time by d (a phase step), period unchanged.
  constexpr void step(duration d) noexcept { t0_ = t0_ + d; }

  [[nodiscard]] constexpr period128 period() const noexcept { return period_; }
  [[nodiscard]] constexpr std::int64_t base_count() const noexcept { return n0_; }
  [[nodiscard]] constexpr instant base_time() const noexcept { return t0_; }

private:
  std::int64_t n0_ = 0;
  instant t0_{};
  period128 period_ = period_from_hz(1);
};

// y as a signed Q.96 fraction (y * 2^96).
using fraction96 = wide::Int<128>;

constexpr fraction96 fraction_from_ratio(std::int64_t num, std::int64_t den) noexcept {
  using W = wide::Int<256>;
  return fraction96(detail::div_nearest(W(num) << 96, W(den)));
}
inline constexpr fraction96 ppb(std::int64_t n) noexcept {
  return fraction_from_ratio(n, 1'000'000'000);
}

class rate_map {
public:
  constexpr rate_map() noexcept = default;
  constexpr rate_map(instant in0, instant out0, fraction96 y) noexcept
      : in0_(in0), out0_(out0), y_(y) {}

  [[nodiscard]] constexpr instant apply(instant t) const noexcept {
    using W = wide::Int<256>;
    const q64 d = (t - in0_).v;
    const W extra = detail::div_nearest(W(d) * W(y_), W(1) << 96);
    return out0_ + duration::from_q64(d + q64(extra));
  }
  // The input time mapping to t (to 2^-64 s).
  [[nodiscard]] constexpr instant inverse(instant t) const noexcept {
    using W = wide::Int<256>;
    const W d = W((t - out0_).v) << 96;
    const W one_plus_y = (W(1) << 96) + W(y_);
    return in0_ + duration::from_q64(q64(detail::div_nearest(d, one_plus_y)));
  }
  // this after first: t -> this(first(t)).
  [[nodiscard]] constexpr rate_map after(const rate_map& first) const noexcept {
    using W = wide::Int<256>;
    const W yy = detail::div_nearest(W(y_) * W(first.y_), W(1) << 96);
    return {first.in0_, apply(first.out0_), fraction96(W(y_) + W(first.y_) + yy)};
  }
  // A new rate from input time t on, continuous there.
  constexpr void set_rate(instant t, fraction96 y) noexcept {
    out0_ = apply(t);
    in0_ = t;
    y_ = y;
  }
  [[nodiscard]] constexpr fraction96 rate() const noexcept { return y_; }

private:
  instant in0_{};
  instant out0_{};
  fraction96 y_{};
};

// Removing an offset without a step: the correction grows at `rate` (fraction96, > 0 and
// below 1) from `start` until it equals `offset`, then stays.
class slew {
public:
  constexpr slew() noexcept = default;
  constexpr slew(instant start, duration offset, fraction96 rate) noexcept
      : start_(start), offset_(offset), rate_(rate) {
    VTR_ASSERT(!rate.negative() && !rate.is_zero() && rate < fraction96(wide::UInt<128>(1u) << 96));
  }

  [[nodiscard]] constexpr duration correction(instant t) const noexcept {
    if (t <= start_)
      return {};
    using W = wide::Int<256>;
    const W ramp = detail::div_floor(W((t - start_).v) * W(rate_), W(1) << 96); // >= 0
    const q64 mag = offset_.v.negative() ? -offset_.v : offset_.v;
    if (W(mag) <= ramp)
      return offset_;
    return duration::from_q64(offset_.v.negative() ? -q64(ramp) : q64(ramp));
  }
  [[nodiscard]] constexpr instant apply(instant t) const noexcept { return t + correction(t); }
  // When the full offset has been applied.
  [[nodiscard]] constexpr instant end() const noexcept {
    using W = wide::Int<256>;
    const q64 mag = offset_.v.negative() ? -offset_.v : offset_.v;
    const W n = W(mag) << 96;
    W q = detail::div_floor(n, W(rate_));
    if (!(q * W(rate_) == n))
      q += W(1); // ceil
    return start_ + duration::from_q64(q64(q));
  }

private:
  instant start_{};
  duration offset_{};
  fraction96 rate_ = fraction96(wide::UInt<128>(1u) << 86); // ~1e-3
};

} // namespace vtr::timebase
