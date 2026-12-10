// Conversions between a hardware counter's ticks and nanoseconds (the x86 TSC, the Arm
// generic timer, a microcontroller's timer) with 64x64->128-bit multiplies and no 128-bit
// division: freestanding native code has no compiler-rt (__udivti3). Fixed point with 32
// fractional bits. 32-bit targets have no 128-bit integer: there the product is formed
// from 32-bit halves (mul_shift32_portable), which the tests check against the 128-bit
// one.
#pragma once

#include <cstdint>
#include <initializer_list>

namespace vtr::time {

namespace detail {
// (a * b) >> 32, saturated at the largest 64-bit value, from four 32x32->64 products.
constexpr std::uint64_t mul_shift32_portable(std::uint64_t a, std::uint64_t b) noexcept {
  constexpr std::uint64_t max = ~std::uint64_t{0};
  const std::uint64_t ah = a >> 32, al = a & 0xffffffffu, bh = b >> 32, bl = b & 0xffffffffu;
  const std::uint64_t hh = ah * bh;
  if (hh >> 32)
    return max;
  std::uint64_t r = hh << 32;
  for (const std::uint64_t part : {ah * bl, al * bh, (al * bl) >> 32}) {
    if (r > max - part)
      return max;
    r += part;
  }
  return r;
}
} // namespace detail

struct tick_scale {
#ifdef __SIZEOF_INT128__
  __extension__ using u128 = unsigned __int128; // GCC and Clang; -Wpedantic rejects it
#endif

  std::uint64_t ns_mult = 0;   // ns = ticks * ns_mult >> 32
  std::uint64_t tick_mult = 0; // ticks = ns * tick_mult >> 32

  // `hz` from 1 Hz to 100 GHz (the callers refuse others).
  static constexpr tick_scale from_hz(std::uint64_t hz) noexcept {
    tick_scale s;
    s.ns_mult = (1'000'000'000ull << 32) / hz;
    // (hz << 32) / 1e9 without overflowing: quotient and remainder separately. Truncating
    // hz first (hz / 1000) made this 1e-6 too small, so timer deadlines fired early by an
    // amount growing with uptime (about 1 ms per 1000 s).
    s.tick_mult = ((hz / 1'000'000'000) << 32) + ((hz % 1'000'000'000) << 32) / 1'000'000'000;
    return s;
  }
  // Both saturate at the largest tick or nanosecond: a deadline centuries ahead stays far
  // ahead instead of wrapping into the past (an idle loop would then spin).
  [[nodiscard]] constexpr std::uint64_t to_ns(std::uint64_t t) const noexcept {
    return mul_shift32(t, ns_mult);
  }
  [[nodiscard]] constexpr std::uint64_t to_ticks(std::uint64_t ns) const noexcept {
    return mul_shift32(ns, tick_mult);
  }
  static constexpr std::uint64_t mul_shift32(std::uint64_t a, std::uint64_t b) noexcept {
#ifdef __SIZEOF_INT128__
    const u128 v = (static_cast<u128>(a) * b) >> 32;
    return v > ~std::uint64_t{0} ? ~std::uint64_t{0} : static_cast<std::uint64_t>(v);
#else
    return detail::mul_shift32_portable(a, b);
#endif
  }
  // The first tick whose time (to_ns) is at or past `ns`, give or take a tick: a timer
  // armed for it never fires before a clock reading of `ns`. Both conversions truncate, so
  // to_ticks alone can name a tick that reads a little earlier.
  [[nodiscard]] constexpr std::uint64_t deadline_tick(std::uint64_t ns) const noexcept {
    std::uint64_t t = to_ticks(ns);
    for (int i = 0; i < 8 && t != ~std::uint64_t{0} && to_ns(t) < ns; ++i)
      t += to_ticks(ns - to_ns(t)) + 1;
    return t;
  }
};

} // namespace vtr::time
