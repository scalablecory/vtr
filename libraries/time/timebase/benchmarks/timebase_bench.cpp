// Per-timestamp costs: what a PPS capture, a packet timestamp or a scheduled edge pays.
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/timebase/clock_map.hpp>
#include <vtr/timebase/fixed.hpp>
#include <vtr/timebase/timescale.hpp>

using namespace vtr::timebase;

BENCHMARK("timebase: counter_map apply (count to TAI)", n) {
  const counter_map m(0, instant::from_seconds(1'700'000'000), period_from_hz(240'000'000));
  std::int64_t c = 123456789;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(c);
    auto t = m.apply(c);
    vtr::bench::do_not_optimize(t);
    c += 240'000'000;
  }
}

BENCHMARK("timebase: counter_map inverse (TAI to count)", n) {
  const counter_map m(0, instant::from_seconds(1'700'000'000), period_from_hz(240'000'000));
  instant t = instant::from_seconds(1'700'000'100);
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(t);
    auto c = m.inverse(t);
    vtr::bench::do_not_optimize(c);
    t = t + duration::seconds(1);
  }
}

BENCHMARK("timebase: split into ns and 2^-16 ns (a PTP-style timestamp)", n) {
  instant t = instant::from_seconds(1'700'000'000) + duration::ratio(1, 3);
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(t);
    auto s = split_decimal(t.v, 1'000'000'000, 16);
    vtr::bench::do_not_optimize(s);
    t = t + duration::nanoseconds(7);
  }
}

BENCHMARK("timebase: TAI to UTC to 32.32 binary fixed (an NTP-style timestamp)", n) {
  const leap_table leaps = leap_table::builtin();
  instant t = instant::from_seconds(1'700'000'000);
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(t);
    const auto u = leaps.to_utc(t);
    auto ts = to_binary_fixed<32>((q64(u->posix) << 64) + q64(vtr::wide::UInt<128>(u->fraction)));
    vtr::bench::do_not_optimize(ts);
    t = t + duration::nanoseconds(7);
  }
}

VTR_BENCH_MAIN
