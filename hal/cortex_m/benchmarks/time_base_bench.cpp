// The clock read's arithmetic on the host: the time base's 64-bit tick count from the
// wrap count and the 32-bit counter, and ticks to nanoseconds by the 32-bit-half product
// a Cortex-M uses (no 128-bit integer there). On the target the clock read adds two
// timer register reads to these.
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/cortex_m/cmsdk_timer.hpp>
#include <vtr/time/tick_scale.hpp>

BENCHMARK("cortex-m: elapsed ticks from wraps and the counter", n) {
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto c = static_cast<std::uint32_t>(~(i * 2654435761u));
    sum +=
        vtr::cortex_m::cmsdk_timer::elapsed(static_cast<std::uint32_t>(i >> 12), c, (i & 7) == 0);
  }
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("cortex-m: ticks to ns, 32-bit-half product", n) {
  constexpr auto s = vtr::time::tick_scale::from_hz(20'000'000);
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += vtr::time::detail::mul_shift32_portable(i * 0x9e3779b97f4au, s.ns_mult);
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("cortex-m: ticks to ns, 128-bit product (64-bit targets)", n) {
  constexpr auto s = vtr::time::tick_scale::from_hz(20'000'000);
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += s.to_ns(i * 0x9e3779b97f4au);
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
