// Monotonic time types (decision 0015). Freestanding: no <chrono> dependency.
#pragma once

#include <compare>
#include <concepts>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace vtr::time {

// Saturating 64-bit arithmetic: every operation on duration and instant clamps to the
// type's range instead of overflowing (signed overflow is undefined behaviour).
namespace detail {
inline constexpr std::int64_t sat_max = std::numeric_limits<std::int64_t>::max();
inline constexpr std::int64_t sat_min = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t sat_add(std::int64_t a, std::int64_t b) noexcept {
  std::int64_t r = 0;
  if (__builtin_add_overflow(a, b, &r))
    return b > 0 ? sat_max : sat_min;
  return r;
}
constexpr std::int64_t sat_sub(std::int64_t a, std::int64_t b) noexcept {
  std::int64_t r = 0;
  if (__builtin_sub_overflow(a, b, &r))
    return b < 0 ? sat_max : sat_min;
  return r;
}
constexpr std::int64_t sat_mul(std::int64_t a, std::int64_t b) noexcept {
  std::int64_t r = 0;
  if (__builtin_mul_overflow(a, b, &r))
    return (a < 0) == (b < 0) ? sat_max : sat_min;
  return r;
}
constexpr std::int64_t sat_div(std::int64_t a, std::int64_t b) noexcept {
  return a == sat_min && b == -1 ? sat_max : a / b;
}
} // namespace detail

// Signed nanosecond count. It is made from and scaled by whole numbers: a floating value
// is refused, here and by nanoseconds() to hours(), since its fraction would be lost
// (seconds(0.5) would be no time at all).
struct duration {
  std::int64_t ns = 0;

  constexpr auto operator<=>(const duration&) const = default;
  constexpr duration operator+(duration o) const noexcept { return {detail::sat_add(ns, o.ns)}; }
  constexpr duration operator-(duration o) const noexcept { return {detail::sat_sub(ns, o.ns)}; }
  constexpr duration operator*(std::int64_t k) const noexcept { return {detail::sat_mul(ns, k)}; }
  constexpr duration operator/(std::int64_t k) const noexcept { return {detail::sat_div(ns, k)}; }
  template <std::floating_point F>
  duration operator*(F) const = delete;
  template <std::floating_point F>
  duration operator/(F) const = delete;
  constexpr duration& operator+=(duration o) noexcept { return *this = *this + o; }
  constexpr duration& operator-=(duration o) noexcept { return *this = *this - o; }
  [[nodiscard]] constexpr std::int64_t count_ms() const noexcept { return ns / 1'000'000; }
  [[nodiscard]] constexpr std::int64_t count_us() const noexcept { return ns / 1'000; }
  static constexpr duration max() noexcept { return {detail::sat_max}; }
  static constexpr duration min() noexcept { return {detail::sat_min}; }
  static constexpr duration zero() noexcept { return {0}; }
};

constexpr duration nanoseconds(std::int64_t v) noexcept { return {v}; }
constexpr duration microseconds(std::int64_t v) noexcept { return {detail::sat_mul(v, 1'000)}; }
constexpr duration milliseconds(std::int64_t v) noexcept { return {detail::sat_mul(v, 1'000'000)}; }
constexpr duration seconds(std::int64_t v) noexcept { return {detail::sat_mul(v, 1'000'000'000)}; }
constexpr duration minutes(std::int64_t count) noexcept { return seconds(60) * count; }
constexpr duration hours(std::int64_t count) noexcept { return seconds(3600) * count; }
template <std::floating_point F>
duration nanoseconds(F) = delete;
template <std::floating_point F>
duration microseconds(F) = delete;
template <std::floating_point F>
duration milliseconds(F) = delete;
template <std::floating_point F>
duration seconds(F) = delete;
template <std::floating_point F>
duration minutes(F) = delete;
template <std::floating_point F>
duration hours(F) = delete;

// A point on one monotonic clock: nanoseconds since that clock's (arbitrary) epoch.
struct instant {
  std::int64_t ns = 0;

  constexpr auto operator<=>(const instant&) const = default;
  // Saturating, so "now + max()" means "never" and min() is below every instant (one
  // before the clock's epoch is a valid value), with negative durations as well.
  constexpr instant operator+(duration d) const noexcept { return {detail::sat_add(ns, d.ns)}; }
  constexpr instant operator-(duration d) const noexcept { return {detail::sat_sub(ns, d.ns)}; }
  constexpr duration operator-(instant o) const noexcept { return {detail::sat_sub(ns, o.ns)}; }
  constexpr instant& operator+=(duration d) noexcept { return *this = *this + d; }
  [[nodiscard]] constexpr duration since_epoch() const noexcept { return {ns}; }
  static constexpr instant max() noexcept { return {std::numeric_limits<std::int64_t>::max()}; }
  // The earliest instant, below every other (instants before the clock's epoch included).
  static constexpr instant min() noexcept { return {std::numeric_limits<std::int64_t>::min()}; }
};

// A monotonic clock. Implementations: Linux CLOCK_MONOTONIC (uring), the TSC (x86-64), the
// Arm generic timer (AArch64), the machine timer (RV32) and the board timer (Cortex-M), the
// simulation's virtual clock; each runs io::testing::clock_contract (async-io).
// Errors (decision 0096 item 4): none. Reading a clock has no failure, so now() is
// noexcept, which this concept requires (item 15: a clock is read from interrupt handlers,
// completion and timer callbacks).
template <class C>
concept clock = requires(C& c) {
  { c.now() } noexcept -> std::same_as<instant>;
};

// Any clock, for code that must not be templated on it (one indirect call per read). A
// function that takes a clock_ref is given the clock itself. It only points to the clock,
// which has to live longer; one that is gone after the call does not compile.
class clock_ref {
public:
  template <clock C>
    requires(!std::same_as<std::remove_cv_t<C>, clock_ref>)
  clock_ref(C& c) noexcept // NOLINT(google-explicit-constructor): a clock is given as it is
      : ctx_(const_cast<std::remove_cv_t<C>*>(__builtin_addressof(c))),
        fn_([](void* p) noexcept { return static_cast<C*>(p)->now(); }) {}
  template <clock C>
    requires(!std::same_as<std::remove_cv_t<C>, clock_ref>)
  clock_ref(const C&&) = delete; // a temporary clock would be gone before it is read
  instant now() const noexcept { return fn_(ctx_); }

private:
  void* ctx_;
  instant (*fn_)(void*) noexcept;
};

namespace detail {
void this_time_is_too_long(); // not constexpr: the call is the error, and its name the reason
// `count` units, for the literals below.
consteval duration whole(unsigned long long count, duration unit) {
  if (count > static_cast<unsigned long long>(duration::max().ns / unit.ns))
    this_time_is_too_long();
  return unit * static_cast<std::int64_t>(count);
}
} // namespace detail

} // namespace vtr::time

// Lengths as they are said: 12_min, 250_ms. Whole numbers, worked out by the compiler, which
// refuses one that is longer than a duration holds. Seen after `using namespace vtr`, or
// `using namespace vtr::literals` alone.
namespace vtr {
inline namespace literals {
inline namespace time_literals {
consteval time::duration operator""_ns(unsigned long long n) {
  return time::detail::whole(n, time::nanoseconds(1));
}
consteval time::duration operator""_us(unsigned long long n) {
  return time::detail::whole(n, time::microseconds(1));
}
consteval time::duration operator""_ms(unsigned long long n) {
  return time::detail::whole(n, time::milliseconds(1));
}
consteval time::duration operator""_s(unsigned long long n) {
  return time::detail::whole(n, time::seconds(1));
}
consteval time::duration operator""_min(unsigned long long n) {
  return time::detail::whole(n, time::minutes(1));
}
consteval time::duration operator""_h(unsigned long long n) {
  return time::detail::whole(n, time::hours(1));
}
} // namespace time_literals
} // namespace literals
} // namespace vtr
