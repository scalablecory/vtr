// Host test of the TSC conversions behind the bare-metal clock and timer.
#include <vtr/testing/testing.hpp>
#include <vtr/x86_64/tsc_math.hpp>

using vtr::x86_64::tsc_scale;

TEST_CASE("tsc: a kvmclock shift of 64 or more, or one losing bits, is refused") {
  // Phase 7 review: the shift was used as is, undefined for 64 and more.
  using vtr::x86_64::kvmclock_hz;
  const std::uint64_t base = (1'000'000'000ull << 32) / 0x80000000u; // mul 2^31: 2 GHz
  CHECK_EQ(kvmclock_hz(base, 0), 2'000'000'000u);
  CHECK_EQ(kvmclock_hz(base * 2, 1), 2'000'000'000u);
  CHECK_EQ(kvmclock_hz(base / 2, -1), 2'000'000'000u);
  for (int s : {64, 100, 127, -64, -128, -40, 40})
    CHECK_EQ(kvmclock_hz(base, s), 0u);
  CHECK_EQ(kvmclock_hz(1, 0), 0u); // 1 Hz: not a TSC
}

TEST_CASE("tsc: a deadline tick never reads before its deadline") {
  for (std::uint64_t hz : {1'000'000'000ull, 2'793'000'000ull, 2'800'123'457ull, 3'999'999'999ull,
                           24'000'000ull, 5'200'000'001ull}) {
    const auto s = tsc_scale::from_hz(hz);
    // From boot to more than a year of uptime.
    for (std::uint64_t ns = 1; ns < 40'000'000'000'000'000ull; ns = ns * 3 + 7) {
      const std::uint64_t t = s.deadline_tick(ns);
      CHECK(s.to_ns(t) >= ns);
      // ... and is not late by more than a couple of nanoseconds, or one tick when a tick
      // is longer than that.
      CHECK(s.to_ns(t) <= ns + 2 || s.to_ns(t - 1) < ns);
    }
  }
}

TEST_CASE("tsc: tick multiplier is exact to 32 fractional bits") {
  // With hz / 1000 truncated first, 2,800,123,457 Hz lost 457 Hz: 457,000 ticks (163 us)
  // short after 1000 s. Now the error is under ns / 2^32 ticks (233 here).
  const auto s = tsc_scale::from_hz(2'800'123'457ull);
  const std::uint64_t ns = 1'000'000'000'000ull; // 1000 s
  const std::uint64_t exact = 2'800'123'457'000ull;
  const std::uint64_t got = s.to_ticks(ns);
  CHECK(got <= exact);
  CHECK(exact - got <= ns >> 32);
}

TEST_CASE("tsc: a deadline beyond the tick range saturates, not wraps into the past") {
  // Phase 7 review: at 3 GHz ns = 0x5555555555555600 (195 years) gave tick 0x203.
  const auto s = tsc_scale::from_hz(3'000'000'000ull);
  const std::uint64_t far = 0x5555555555555600ull;
  CHECK_EQ(s.to_ticks(far), ~std::uint64_t{0});
  CHECK_EQ(s.deadline_tick(far), ~std::uint64_t{0});
  CHECK_EQ(s.deadline_tick(~std::uint64_t{0}), ~std::uint64_t{0});
  const auto slow = tsc_scale::from_hz(24'000'000ull); // 24 MHz: ticks longer than ns
  CHECK_EQ(slow.to_ns(~std::uint64_t{0}), ~std::uint64_t{0});
}
