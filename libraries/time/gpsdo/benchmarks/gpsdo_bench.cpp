// What one second of disciplining costs the MCU (estimation, integrity, mode, control).
#include <array>
#include <cstdint>
#include <memory>

#include <vtr/bench/bench.hpp>
#include <vtr/gpsdo/characterize.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/gpsdo/ensemble.hpp>

using namespace vtr::gpsdo;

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

namespace {
// The HAT's layout (plan/adhoc/gpsdo-hat.md): GNSS PPS and an external PPS (references,
// one correlation group), the receiver's CLK_OUT, the TCXO, the Pi's clock and an
// external 10 MHz (oscillators), the ensemble PPS read back (derived).
clock_ensemble_config<7, 1> hat_config() {
  clock_ensemble_config<7, 1> c;
  c.local = {0.0, 1e-24, 1e-30, 1e-44};
  c.members[0].role = c.members[1].role = member_role::reference;
  c.members[0].variance = c.members[1].variance = 9e-18;
  c.members[0].group = c.members[1].group = 0;
  c.groups[0] = {4e-18, 0.9};
  for (std::size_t i = 2; i < 6; ++i) {
    c.members[i].variance = 1e-22;
    c.members[i].noise = {0.0, 1e-20, 1e-26, 0.0};
  }
  c.members[6].role = member_role::derived;
  c.members[6].variance = 1e-20;
  return c;
}
} // namespace

BENCHMARK("gpsdo: clock_ensemble update (7 members, 1 group, 25 states)", n) {
  auto e = std::make_unique<clock_ensemble<7, 1>>(hat_config());
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto k = static_cast<std::int64_t>(i);
    std::array<phase_sample, 7> z{};
    for (std::size_t m = 0; m < 7; ++m)
      z[m] = {true, k, 1e-9 * static_cast<double>(m)};
    auto out = e->update(z);
    vtr::bench::do_not_optimize(out);
  }
}

BENCHMARK("gpsdo: characterizer add (7 members, 28 pairs, 8 taus)", n) {
  auto c = std::make_unique<characterizer<7, 8>>();
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto k = static_cast<std::int64_t>(i);
    std::array<phase_sample, 7> z{};
    for (std::size_t m = 0; m < 7; ++m)
      z[m] = {true, k, 1e-12 * static_cast<double>((i * 2654435761u + m) % 1000)};
    c->add(z);
    vtr::bench::do_not_optimize(c->epochs());
  }
}

VTR_BENCH_MAIN
