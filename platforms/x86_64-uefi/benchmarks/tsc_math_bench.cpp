// The clock's conversions run on every clock read (to_ns) and every timer arm
// (deadline_tick); 128-bit multiplies, no division (the native build has no compiler-rt).
#include <vtr/bench/bench.hpp>
#include <vtr/platform/tsc_math.hpp>

namespace {
constexpr auto scale = vtr::platform::detail::tsc_scale::from_hz(2'793'437'000);
}

BENCHMARK("platform: TSC ticks to nanoseconds", n) {
  std::uint64_t t = 123'456'789'012;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(t);
    vtr::bench::do_not_optimize(scale.to_ns(t + i));
  }
}

BENCHMARK("platform: deadline to TSC tick", n) {
  std::uint64_t ns = 86'400'000'000'000;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(ns);
    vtr::bench::do_not_optimize(scale.deadline_tick(ns + i * 1000));
  }
}

VTR_BENCH_MAIN
