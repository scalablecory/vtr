// What one second of disciplining costs the MCU (estimation, integrity, mode, control),
// and what one captured edge costs (decode, calibrate, extend, phase).
#include <array>
#include <cstdint>

#include <vtr/bench/bench.hpp>
#include <vtr/gpsdo/capture.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/gpsdo/ensemble.hpp>

using namespace vtr::gpsdo;

namespace {

// A table trained on a uniform sweep of codes (its contents do not change the cost).
const code_density<1024>& bench_table() {
  static const code_density<1024> cal = [] {
    code_density<1024> c(density_config{100'000, 1 << 16, 1 << 20});
    for (std::uint32_t i = 0; i < (1u << 17); ++i)
      c.add((i * 7919u) % 100'000u);
    c.update();
    return c;
  }();
  return cal;
}

} // namespace

BENCHMARK("gpsdo: capture one edge (decode, calibrate, extend, window check)", n) {
  const tdc_converter conv(converter_config{100'000, 24, 15, 0});
  const auto& cal = bench_table();
  std::array<std::uint8_t, 6> bytes{};
  std::int64_t period = 1'000'000;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto stop = static_cast<std::uint32_t>((i * 7919u) % 100'000u);
    const auto id = static_cast<std::uint32_t>(period) & 0xFF'FFFFu;
    bytes = {static_cast<std::uint8_t>(id >> 16),  static_cast<std::uint8_t>(id >> 8),
             static_cast<std::uint8_t>(id),        static_cast<std::uint8_t>(stop >> 16),
             static_cast<std::uint8_t>(stop >> 8), static_cast<std::uint8_t>(stop)};
    vtr::bench::do_not_optimize(bytes);
    const auto raw = decode_result(bytes, conv.config());
    const auto t = conv.convert(*raw, {period * 15 + (stop * 15) / 100'000 - 2, 5}, cal);
    vtr::bench::do_not_optimize(t);
    period += 33'333;
  }
}

BENCHMARK("gpsdo: clock-rate input sample (frequency unwrap)", n) {
  frequency_config c;
  c.period_num = 5;
  c.period_den = 6;
  c.max_offset = 1e-6;
  c.noise = 1e-9;
  frequency_phase fp(c);
  ref_time t{1000, 0};
  for (std::uint64_t i = 0; i < n; ++i) {
    t = t + ref_time{33'335, 0x0012'3456u}; // 40002 input periods and 2.8e-4 of a period
    const auto s = fp.add(t);
    vtr::bench::do_not_optimize(s);
  }
}

BENCHMARK("gpsdo: code-density add (one uncorrelated edge)", n) {
  static code_density<1024> c(density_config{100'000, 1 << 20, 1 << 28});
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(c.add(static_cast<std::uint32_t>((i * 7919u) % 100'000u)));
}

BENCHMARK("gpsdo: discipline update (one PPS second)", n) {
  discipline_config c;
  c.ocxo = {0.0, 1e-24, 1e-30, 1e-44};
  c.measurement_variance = 9e-18;
  discipline d(c);
  double phase = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto out = d.update(phase_sample{true, static_cast<std::int64_t>(i), phase});
    d.applied(out.request);
    phase += 1e-12;
    vtr::bench::do_not_optimize(out);
  }
}

BENCHMARK("gpsdo: ensemble update (two measurements)", n) {
  ensemble_config c;
  c.ocxo = {0.0, 1e-24, 1e-30, 1e-44};
  c.tcxo = {0.0, 1e-20, 1e-26, 1e-40};
  c.gnss_variance = 9e-18;
  c.capture_variance = 3e-19;
  ensemble e(c);
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto k = static_cast<std::int64_t>(i);
    auto out = e.update(phase_sample{true, k, 1e-9}, phase_sample{true, k, 2e-9});
    vtr::bench::do_not_optimize(out);
  }
}

VTR_BENCH_MAIN
