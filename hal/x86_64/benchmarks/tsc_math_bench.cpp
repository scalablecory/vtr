// The clock's conversions run on every clock read (to_ns) and every timer arm
// (deadline_tick); 128-bit multiplies, no division (the native build has no compiler-rt).
#include <vtr/bench/bench.hpp>
#include <vtr/x86_64/tsc_math.hpp>

namespace {
// An image learns its scale at boot, so each case hides it from the compiler.
constexpr auto measured_scale = vtr::x86_64::tsc_scale::from_hz(2'793'437'000);
} // namespace

BENCHMARK("x86_64: TSC ticks to nanoseconds", n) {
  auto scale = measured_scale;
  std::uint64_t t = 123'456'789'012;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::hide(scale);
    vtr::bench::hide(t);
    vtr::bench::do_not_optimize(scale.to_ns(t + i));
  }
}

BENCHMARK("x86_64: deadline to TSC tick", n) {
  auto scale = measured_scale;
  std::uint64_t ns = 86'400'000'000'000;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::hide(scale);
    vtr::bench::hide(ns);
    vtr::bench::do_not_optimize(scale.deadline_tick(ns + i * 1000));
  }
}

VTR_BENCH_MAIN
