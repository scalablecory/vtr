#include <cmath>
#include <cstdint>
#include <vector>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/stability/total.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::clocksim;

namespace {
// Overlapping AVAR of a phase record in seconds, exactly on femtosecond integers.
double avar_of(const std::vector<double>& phase, std::uint64_t m) {
  std::vector<std::int64_t> fs(phase.size());
  for (std::size_t i = 0; i < phase.size(); ++i)
    fs[i] = static_cast<std::int64_t>(std::llround(phase[i] * 1e15));
  return vtr::stability::avar(fs, m, 1'000'000'000'000'000)->to_double();
}
} // namespace

TEST_CASE("clocksim: oscillator Allan variance follows the model's formula") {
  oscillator_params p;
  p.noise = {0.0, 1e-22, 3e-28, 0.0}; // white FM 1e-11 at 1 s, random walk above 1000 s
  oscillator osc(p, 1);
  std::vector<double> phase;
  for (int k = 0; k < (1 << 17); ++k) {
    osc.step(1.0);
    phase.push_back(osc.phase());
  }
  for (const std::uint64_t m : {1u, 10u, 100u, 1000u, 4000u}) {
    const double want = vtr::estimation::model_avar(p.noise, 0.0, static_cast<double>(m));
    const double got = avar_of(phase, m);
    // The estimate's relative standard deviation is about sqrt(2 m / N) at most (25% at
    // m = 4000 over 2^17 samples).
    CHECK(std::fabs(got / want - 1) < (m >= 1000 ? 0.35 : 0.1));
  }
}

TEST_CASE("clocksim: flicker FM gives a flat Allan deviation between its corners") {
  oscillator_params p;
  p.flicker_fm = 1e-11;
  oscillator osc(p, 2);
  std::vector<double> phase;
  for (int k = 0; k < (1 << 17); ++k) {
    osc.step(1.0);
    phase.push_back(osc.phase());
  }
  const double a10 = std::sqrt(avar_of(phase, 10));
  const double a100 = std::sqrt(avar_of(phase, 100));
  const double a1000 = std::sqrt(avar_of(phase, 1000));
  CHECK(a100 / a10 > 0.65);
  CHECK(a100 / a10 < 1.5);
  CHECK(a1000 / a100 > 0.65);
  CHECK(a1000 / a100 < 1.5);
  CHECK(a100 > 0.3e-11);
  CHECK(a100 < 3e-11);
}

TEST_CASE("clocksim: deterministic terms integrate exactly into phase") {
  oscillator_params p;
  p.y0 = 2e-8;
  p.drift = 1e-13;
  p.temp_coeff = 1e-10;
  p.efc1 = 1e-7;
  p.code_min = 0;
  p.code_max = 1000;
  oscillator osc(p, 3);
  // Mid-scale EFC (u = 0) at the reference temperature: y = y0 + drift t.
  for (int k = 0; k < 100; ++k)
    osc.step(1.0, 25.0, 500.0);
  const double t = 100.0;
  CHECK(std::fabs(osc.phase() - (p.y0 * t + p.drift * t * t / 2)) < 1e-18);
  // Full-scale EFC adds 1e-7; +2 K adds 2e-10.
  osc.step(1.0, 27.0, 1000.0);
  CHECK(std::fabs(osc.frequency() - (p.y0 + p.drift * 101 + 1e-7 + 2e-10)) < 1e-20);
  CHECK(osc.efc_frequency(0.0) == -1e-7);
}

TEST_CASE("clocksim: receiver PPS sawtooth, qErr correction and outages") {
  receiver_params p;
  p.clock_period = 8e-9;
  p.clock_y = 1.3e-7; // 130 ns per second: 2 ns of sawtooth phase per second
  p.noise = 1e-9;
  p.bias = 50e-9;
  p.qerr_noise = 0.0;
  gnss_receiver rx(p, 4);
  REQUIRE(rx.add_outage(100, 110));
  double corrected_sq = 0, raw_sq = 0;
  for (std::int64_t k = 0; k < 2000; ++k) {
    const auto e = rx.pps(k);
    CHECK_EQ(e.valid, !(k >= 100 && k < 110));
    // The emitted edge lags the ideal instant by [0, 8 ns): qErr = ideal - edge.
    CHECK(e.qerr <= 0.0);
    CHECK(e.qerr > -8e-9);
    const double corrected = e.error + e.qerr - p.bias; // = receiver noise only
    corrected_sq += corrected * corrected;
    const double raw = e.error - p.bias;
    raw_sq += raw * raw;
  }
  CHECK(std::fabs(std::sqrt(corrected_sq / 2000) - 1e-9) < 0.1e-9);
  CHECK(std::sqrt(raw_sq / 2000) > 2e-9); // the sawtooth adds about 8 ns / sqrt(12) more
}

TEST_CASE("clocksim: the ninth outage is refused, and the eight before it are kept") {
  gnss_receiver rx({}, 4);
  for (int k = 0; k < 8; ++k)
    CHECK(rx.add_outage(10 * k, 10 * k + 2));
  CHECK(!rx.add_outage(80, 82));
  for (std::int64_t k = 0; k < 90; ++k)
    CHECK_EQ(rx.pps(k).valid, k >= 80 || k % 10 >= 2);
}

TEST_CASE("clocksim: a receiver clock at a multiple of the period hangs the sawtooth") {
  receiver_params p;
  p.clock_period = 8e-9;
  p.clock_y = 1.6e-7; // exactly 20 periods per second: the tick phase never moves
  p.noise = 0.0;
  p.reports_qerr = false;
  gnss_receiver rx(p, 5);
  const double first = rx.pps(0).error;
  for (std::int64_t k = 1; k < 100; ++k)
    CHECK(std::fabs(rx.pps(k).error - first) < 1e-15);
  CHECK(rx.pps(100).qerr == 0.0); // no qErr reported
}

TEST_CASE("clocksim: capture counters read floor((t + x) f) and wrap") {
  CHECK_EQ(capture_count(1.0, 0.0, 240e6, 64), 240'000'000u);
  CHECK_EQ(capture_count(1.0, 1e-9, 240e6, 64), 240'000'000u); // a quarter tick early
  CHECK_EQ(capture_count(1.0, 5e-9, 240e6, 64), 240'000'001u);
  CHECK_EQ(capture_count(20.0, 0.0, 240e6, 32), (4'800'000'000u) & 0xffffffffu);
}
