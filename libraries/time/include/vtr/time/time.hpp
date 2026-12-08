// Monotonic time types (decision 0015). Freestanding: no <chrono> dependency.
#pragma once

#include <compare>
#include <concepts>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace vtr::time {

// Signed nanosecond count.
struct duration {
  std::int64_t ns = 0;

  constexpr auto operator<=>(const duration&) const = default;
  constexpr duration operator+(duration o) const noexcept { return {ns + o.ns}; }
  constexpr duration operator-(duration o) const noexcept { return {ns - o.ns}; }
  constexpr duration operator*(std::int64_t k) const noexcept { return {ns * k}; }
  constexpr duration operator/(std::int64_t k) const noexcept { return {ns / k}; }
  constexpr duration& operator+=(duration o) noexcept {
    ns += o.ns;
    return *this;
  }
  constexpr duration& operator-=(duration o) noexcept {
    ns -= o.ns;
    return *this;
  }
  [[nodiscard]] constexpr std::int64_t count_ms() const noexcept { return ns / 1'000'000; }
  [[nodiscard]] constexpr std::int64_t count_us() const noexcept { return ns / 1'000; }
  static constexpr duration max() noexcept { return {std::numeric_limits<std::int64_t>::max()}; }
  static constexpr duration zero() noexcept { return {0}; }
};

constexpr duration nanoseconds(std::int64_t v) noexcept { return {v}; }
constexpr duration microseconds(std::int64_t v) noexcept { return {v * 1'000}; }
constexpr duration milliseconds(std::int64_t v) noexcept { return {v * 1'000'000}; }
constexpr duration seconds(std::int64_t v) noexcept { return {v * 1'000'000'000}; }

// A point on one monotonic clock: nanoseconds since that clock's (arbitrary) epoch.
struct instant {
  std::int64_t ns = 0;

  constexpr auto operator<=>(const instant&) const = default;
  constexpr instant operator+(duration d) const noexcept {
    // Saturate so "now + max()" means "never".
    if (d.ns > 0 && ns > std::numeric_limits<std::int64_t>::max() - d.ns)
      return max();
    return {ns + d.ns};
  }
  constexpr instant operator-(duration d) const noexcept {
    // Saturate the same way at min() (an instant before the epoch is a valid value).
    if (d.ns > 0 && ns < std::numeric_limits<std::int64_t>::min() + d.ns)
      return min();
    return {ns - d.ns};
  }
  constexpr duration operator-(instant o) const noexcept { return {ns - o.ns}; }
  constexpr instant& operator+=(duration d) noexcept { return *this = *this + d; }
  [[nodiscard]] constexpr duration since_epoch() const noexcept { return {ns}; }
  static constexpr instant max() noexcept { return {std::numeric_limits<std::int64_t>::max()}; }
  // The earliest instant, below every other (instants before the clock's epoch included).
  static constexpr instant min() noexcept { return {std::numeric_limits<std::int64_t>::min()}; }
};

// A monotonic clock. Implementations: Linux CLOCK_MONOTONIC (uring), TSC on the native
// platform, the simulation's virtual clock.
template <class C>
concept clock = requires(C& c) {
  { c.now() } -> std::same_as<instant>;
};

// Type-erased reference to a clock, for code that must not be templated on the clock
// (one indirect call per read).
class clock_ref {
public:
  template <clock C>
    requires(!std::same_as<std::remove_cv_t<C>, clock_ref>)
  explicit clock_ref(C& c) noexcept
      : ctx_(&c), fn_([](void* p) noexcept { return static_cast<C*>(p)->now(); }) {}
  instant now() const noexcept { return fn_(ctx_); }

private:
  void* ctx_;
  instant (*fn_)(void*) noexcept;
};

} // namespace vtr::time
