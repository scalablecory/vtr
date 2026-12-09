// Conversions between TSC ticks and nanoseconds with 64x64->128-bit multiplies and no
// 128-bit division (native code has no compiler-rt). Separate from machine.cpp so the
// arithmetic is tested on the host (tests/tsc_math_test.cpp).
#pragma once

#include <cstdint>

namespace vtr::x86_64 {

__extension__ using u128 = unsigned __int128; // GCC and Clang; -Wpedantic otherwise rejects it

// The TSC frequency from KVM's paravirtual clock: base = 1e9 * 2^32 / tsc_to_system_mul,
// scaled by 2^-shift. 0 (calibrate instead) for a shift that would shift by 64 or more or
// lose the high bits, and for a result outside 1 MHz to 100 GHz: the page is the
// hypervisor's to write, and a garbage frequency makes every timer wrong.
constexpr std::uint64_t kvmclock_hz(std::uint64_t base, int shift) noexcept {
  std::uint64_t hz = 0;
  if (shift >= 0)
    hz = shift >= 64 ? 0 : base >> shift;
  else if (shift > -64 && base <= (~std::uint64_t{0} >> -shift))
    hz = base << -shift;
  return hz >= 1'000'000 && hz <= 100'000'000'000 ? hz : 0;
}

struct tsc_scale {
  std::uint64_t ns_mult = 0;  // ns = ticks * ns_mult >> 32
  std::uint64_t tsc_mult = 0; // ticks = ns * tsc_mult >> 32

  static constexpr tsc_scale from_hz(std::uint64_t hz) noexcept {
    tsc_scale s;
    s.ns_mult = (1'000'000'000ull << 32) / hz;
    // (hz << 32) / 1e9 without overflowing: quotient and remainder separately. Truncating
    // hz first (hz / 1000) made this 1e-6 too small, so timer deadlines fired early by an
    // amount growing with uptime (about 1 ms per 1000 s).
    s.tsc_mult = ((hz / 1'000'000'000) << 32) + ((hz % 1'000'000'000) << 32) / 1'000'000'000;
    return s;
  }
  // Both saturate at the largest tick or nanosecond: a deadline centuries ahead stays far
  // ahead instead of wrapping into the past (an idle loop would then spin).
  [[nodiscard]] constexpr std::uint64_t to_ns(std::uint64_t t) const noexcept {
    return saturate((static_cast<u128>(t) * ns_mult) >> 32);
  }
  [[nodiscard]] constexpr std::uint64_t to_tsc(std::uint64_t ns) const noexcept {
    return saturate((static_cast<u128>(ns) * tsc_mult) >> 32);
  }
  static constexpr std::uint64_t saturate(u128 v) noexcept {
    return v > ~std::uint64_t{0} ? ~std::uint64_t{0} : static_cast<std::uint64_t>(v);
  }
  // The first tick whose time (to_ns) is at or past `ns`, give or take a tick: a timer
  // armed for it never fires before a clock reading of `ns`. Both conversions truncate, so
  // to_tsc alone can name a tick that reads a little earlier.
  [[nodiscard]] constexpr std::uint64_t deadline_tick(std::uint64_t ns) const noexcept {
    std::uint64_t t = to_tsc(ns);
    for (int i = 0; i < 8 && t != ~std::uint64_t{0} && to_ns(t) < ns; ++i)
      t += to_tsc(ns - to_ns(t)) + 1;
    return t;
  }
};

} // namespace vtr::x86_64
