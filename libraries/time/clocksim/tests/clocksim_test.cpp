#include <cmath>
#include <cstdint>
#include <vector>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/stability/total.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/timebase/units.hpp>

using namespace vtr::clocksim;
using namespace vtr::timebase;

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

TEST_CASE("clocksim: an outage comes again each time that it is told, for good") {
  gnss_receiver rx({}, 4);
  REQUIRE(rx.add_outage({.from = s(100), .lasting = s(3), .every = s(50)}));
  REQUIRE(rx.add_outage({.from = s(20), .lasting = s(4)}));
  for (std::int64_t k = 0; k < 5000; ++k) {
    const bool gone = (k >= 100 && (k - 100) % 50 < 3) || (k >= 20 && k < 24);
    REQUIRE(rx.pps(k).valid == !gone);
  }
}

TEST_CASE("clocksim: an outage that cannot be is refused") {
  gnss_receiver rx({}, 4);
  CHECK(!rx.add_outage({.from = s(5)}));                                   // lasts no time
  CHECK(!rx.add_outage({.from = s(5), .lasting = s(-1)}));                 // nor less
  CHECK(!rx.add_outage({.from = s(5), .lasting = s(10), .every = s(10)})); // never back
  CHECK(!rx.add_outage({.from = s(5), .lasting = s(10), .every = s(-20)}));
  CHECK(!rx.add_outage({.from = s(NAN), .lasting = s(10)}));
  CHECK(!rx.add_jump({.from = s(5), .later_by = s(HUGE_VAL)}));
  for (std::int64_t k = 0; k < 100; ++k)
    CHECK(rx.pps(k).valid);
}

TEST_CASE("clocksim: a jump makes each pulse from then on later") {
  receiver_params still{.clock_period = 1e-12, .noise = 0};
  gnss_receiver rx(still, 4);
  REQUIRE(rx.add_jump({.from = s(10), .later_by = us(1)}));
  for (std::int64_t k = 0; k < 20; ++k)
    CHECK(std::fabs(rx.pps(k).error - (k >= 10 ? 1e-6 : 0)) < 2e-12);
}

TEST_CASE("clocksim: a receiver's lasting error has its size, and lasts as long as told") {
  gnss_receiver rx({.clock_period = 1e-12, .noise = 0, .lasting = 3e-9, .lasting_over = 50}, 4);
  double square = 0, after_50 = 0, last[50]{};
  constexpr int count = 400'000;
  for (int k = 0; k < count; ++k) {
    const double now = rx.pps(k).error;
    square += now * now;
    after_50 += now * last[k % 50];
    last[k % 50] = now;
  }
  // 400,000 seconds are 8000 times 50, so the two are known to some hundredths.
  CHECK(std::fabs(std::sqrt(square / count) - 3e-9) < 0.15e-9);
  CHECK(std::fabs(after_50 / square - std::exp(-1.0)) < 0.05);
}

TEST_CASE("clocksim: the conditions of a step do what the bare numbers do") {
  oscillator_params p;
  p.y0 = 2e-8;
  p.temp_coeff = 1e-10;
  p.efc1 = 1e-7;
  p.code_max = 1000;
  p.noise = {0.0, 1e-22, 3e-28, 0.0};
  oscillator numbers(p, 3), words(p, 3);
  numbers.step(10, 27.0, 900, 4e-7);
  words.step(s(10), {.steered = fast(per_million(0.4)), .celsius = 27, .code = 900});
  CHECK(std::fabs(numbers.phase() - words.phase()) < 1e-20);
  CHECK(std::fabs(numbers.frequency() - words.runs().fast().fraction()) < 1e-20);
  numbers.step(1, 25.0, 500); // with no code the DAC is in the middle
  words.step(s(1));
  CHECK(std::fabs(numbers.phase() - words.phase()) < 1e-20);
  CHECK_EQ(words.offset().ahead().seconds(), words.phase());
  const double before = words.phase();
  words.step(s(0));
  CHECK_EQ(words.phase(), before);
  CHECK(vtr::testing::panics([&] { words.step(s(-1)); }));
  CHECK(vtr::testing::panics([&] { words.step(s(NAN)); }));
}

TEST_CASE("clocksim: run() goes in minutes, and warms up on the way") {
  oscillator_params p;
  p.warmup_amplitude = 1e-6;
  p.warmup_time = 300;
  oscillator one(p, 3), other(p, 3);
  one.run(s(150));
  for (const double seconds : {60, 60, 30})
    other.step(seconds, 25.0, 0.5);
  CHECK_EQ(one.phase(), other.phase());
  CHECK_EQ(one.time(), 150.0);
  one.run(s(7200)); // in one step the start would hold for all of it, 7.2 ms
  CHECK(std::fabs(one.phase() - 1e-6 * 300) < 0.15e-6 * 300);
}

TEST_CASE("clocksim: each kind's steadiness is what its numbers say, and its box is as wide") {
  for (const auto& kind :
       {quartz::watch_crystal, quartz::plain_crystal, quartz::tcxo, quartz::ocxo}) {
    auto still = kind; // the noise alone
    still.box = {};
    still.ages = {};
    still.warms_up = {};
    oscillator clock(still, 5);
    std::vector<double> phase;
    for (int k = 0; k < (1 << 15); ++k) {
      clock.step(s(1));
      phase.push_back(clock.phase());
    }
    const double at_1_s = std::sqrt(avar_of(phase, 1));
    const double told = std::hypot(kind.at_1_s, kind.floor);
    CHECK(at_1_s > 0.8 * told);
    CHECK(at_1_s < 1.2 * told);

    double square = 0;
    for (std::uint64_t seed = 0; seed < 2000; ++seed) {
      auto quiet = kind;
      quiet.at_1_s = quiet.floor = 0;
      quiet.wanders = {};
      quiet.warms_up = {};
      oscillator picked(quiet, seed);
      picked.step(s(1));
      square += std::pow(picked.phase(), 2);
    }
    CHECK(std::fabs(std::sqrt(square / 2000) / kind.box.fraction() - 1) < 0.06);
  }
}

TEST_CASE("clocksim: a kind's day adds its ageing, and its DAC pulls to either end") {
  quartz still{.name = "still", .ages = fast(per_billion(3)), .pull = per_million(0.1)};
  oscillator clock(still, 5);
  clock.run(s(86400));
  // Half a day's ageing over a day.
  CHECK(std::fabs(clock.offset().ahead().us() - 1.5e-3 * 86400) < 1e-6 * 86400);
  oscillator pulled(still, 5);
  pulled.step(s(1), {.code = 65535});
  CHECK(std::fabs(pulled.offset().ahead().ns() - 100) < 1e-3);
  pulled.step(s(1), {.code = 0});
  CHECK(std::fabs(pulled.offset().ahead().ns()) < 1e-3);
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
