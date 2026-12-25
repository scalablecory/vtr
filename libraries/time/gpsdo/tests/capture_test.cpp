// The HAT's capture path (capture.hpp, pps.hpp's TDC path) against a simulated AS6500:
// exact integer cases, REFID wraps over long gaps, the coarse/fine boundary on both sides,
// the code-density calibration converging on a converter with a gain error and an INL,
// the PPS and clock-rate channels, and noise statistics with fixed seeds (20 ps rms in).
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <vector>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/clocksim/hat.hpp>
#include <vtr/gpsdo/capture.hpp>
#include <vtr/gpsdo/monitor.hpp>
#include <vtr/gpsdo/pps.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::gpsdo;

TEST_CASE("gpsdo: each refusal of a measurement and each fault of a source has a text") {
  CHECK_EQ(testing::error_text_fault(capture_error::none, capture_error::ambiguous), "");
  CHECK_EQ(testing::error_text_fault(fault::none, fault::noisy), "");
}

namespace {

constexpr double ref_hz = 10e6;
constexpr std::uint32_t divisions = 100'000; // 1 ps LSB at 10 MHz
constexpr double ps = 1e-12 * ref_hz;        // one picosecond, in reference periods
constexpr std::int64_t k_ticks = 15;         // PIO ticks per reference period

// A simulated AS6500 channel, clocksim's (hat.hpp, which the HAT's twin uses too): an
// edge at a true time (whole periods plus a fraction) gains timing noise, falls in the
// period REFID counts, and its fraction of the period is coded through
// (1 + gain) f + inl(f), floored and clamped to [0, divisions).
struct sim_tdc {
  double gain = 0.0;
  double inl1 = 0.0;   // amplitude of a one-cycle INL, periods
  double inl64 = 0.0;  // amplitude of a 64-cycle INL (delay-line structure), periods
  double noise = 0.0;  // rms, periods
  double offset = 0.0; // the channel's fixed delay, periods

  [[nodiscard]] clocksim::as6500_channel channel() const {
    return clocksim::as6500_channel({divisions, 24, gain, inl1, inl64, noise, offset});
  }
  [[nodiscard]] std::uint32_t code(double f) const { return channel().code(f); }
  // The raw result for an edge at period + frac.
  tdc_raw capture(std::int64_t period, double frac, clocksim::normal_source& rng) const {
    const clocksim::tdc_result r = channel().capture(period, frac, rng);
    return {r.refid, r.stop};
  }
};

// The PIO's view of an edge at period + frac: within a few ticks (synchronizer latency).
coarse_window window_of(std::int64_t period, double frac, std::int64_t at_zero = 0) {
  const auto t = period * k_ticks + static_cast<std::int64_t>(std::floor(frac * k_ticks));
  return {at_zero + t - 2, 5};
}

double rms(const std::vector<double>& v) {
  double s = 0;
  for (const double x : v)
    s += x * x;
  return std::sqrt(s / static_cast<double>(v.size()));
}

// Residuals of y about its least-squares line in x.
std::vector<double> detrend(const std::vector<double>& x, const std::vector<double>& y) {
  const double n = static_cast<double>(x.size());
  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  for (std::size_t i = 0; i < x.size(); ++i) {
    sx += x[i];
    sy += y[i];
    sxx += x[i] * x[i];
    sxy += x[i] * y[i];
  }
  const double b = (n * sxy - sx * sy) / (n * sxx - sx * sx), a = (sy - b * sx) / n;
  std::vector<double> r;
  for (std::size_t i = 0; i < x.size(); ++i)
    r.push_back(y[i] - a - b * x[i]);
  return r;
}

// The converter the calibration tests use: codes span 0.998 of the period (200 ps short
// at its end), a 40 ps one-cycle INL and a 10 ps INL of 64 cycles, 20 ps rms noise.
sim_tdc flawed() { return {-2e-3, 40 * ps, 10 * ps, 20 * ps, 0.0}; }

constexpr std::uint64_t train_edges = std::uint64_t{1} << 24;

// A table trained on 2^24 uncorrelated edges of flawed() (fixed seed), built once.
const code_density<1024>& trained() {
  static const code_density<1024> cal = [] {
    code_density<1024> c(density_config{divisions, std::uint64_t{1} << 20, std::uint64_t{1} << 31});
    clocksim::normal_source rng(11);
    const sim_tdc s = flawed();
    for (std::uint64_t i = 0; i < train_edges; ++i)
      c.add(s.capture(0, rng.uniform(), rng).stop);
    c.update();
    return c;
  }();
  return cal;
}

} // namespace

TEST_CASE("capture: the result bytes decode and the empty marker and bad codes are refused") {
  const converter_config c;
  const std::array<std::uint8_t, 6> ok{0x12, 0x34, 0x56, 0x01, 0x86, 0x9f};
  const auto r = decode_result(ok, c);
  REQUIRE(r.has_value());
  CHECK_EQ(r->refid, 0x123456u);
  CHECK_EQ(r->stop, 99'999u); // the largest stop at 100000 divisions
  const std::array<std::uint8_t, 6> empty{0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  CHECK(decode_result(empty, c).error() == capture_error::empty);
  // REFID 0xFFFFFF is a real index (the last before the wrap); only the pair is empty.
  const std::array<std::uint8_t, 6> top{0xff, 0xff, 0xff, 0x00, 0x00, 0x07};
  CHECK(decode_result(top, c)->refid == 0xFF'FFFFu);
  const std::array<std::uint8_t, 6> at_divisions{0, 0, 1, 0x01, 0x86, 0xa0};
  CHECK(decode_result(at_divisions, c).error() == capture_error::stop_range);
  converter_config narrow;
  narrow.refid_bits = 20;
  const std::array<std::uint8_t, 6> wide_id{0x10, 0, 0, 0, 0, 1};
  CHECK(decode_result(wide_id, narrow).error() == capture_error::refid_range);
  const std::array<std::uint8_t, 6> fits{0x0f, 0xff, 0xff, 0, 0, 1};
  CHECK(decode_result(fits, narrow).has_value());
}

TEST_CASE("capture: an edge converts to its exact period and fraction") {
  const tdc_converter conv(converter_config{divisions, 24, 15, 1000});
  // REFID 5, a quarter of the period: 5.25 periods = 78.75 ticks after index 0's edge.
  const auto t = conv.convert({5, 25'000}, {1000 + 78, 2});
  REQUIRE(t.has_value());
  CHECK(*t == (ref_time{5, 1u << 30}));
  // The stop rounds to the nearest 2^-32 period: 1 LSB = 2^32 / 1e5 = 42949.67296.
  CHECK(conv.convert({5, 1}, {1000 + 75, 1})->frac == 42'950u);
  // The arithmetic of ref_time is exact, including the fraction's borrow and carry.
  const ref_time a{5, 3u << 30}, b{7, 1u << 30};
  CHECK((b - a) == (ref_time{1, 1u << 31}));
  CHECK((a - b) == (ref_time{-2, 1u << 31}));
  CHECK((a + (b - a)) == b);
  CHECK(interval(a, b, ref_time{0, 1u << 31}) == (ref_time{1, 0}));
  CHECK((a - b).periods() == -1.5);
  CHECK(ref_time::from_q32(-1) == (ref_time{-1, 0xFFFF'FFFFu}));
}

TEST_CASE("capture: REFID is extended across its wraps from the coarse count") {
  const tdc_converter conv(converter_config{divisions, 24, 15, -77});
  // An edge 1e13 periods (11.6 days, 596046 wraps of the 24-bit index) after index 0.
  const std::int64_t far = 10'000'000'000'000 + 12'345;
  const auto t = conv.convert({static_cast<std::uint32_t>(far) & 0xFF'FFFFu, 50'000},
                              window_of(far, 0.5, -77));
  REQUIRE(t.has_value());
  CHECK(*t == (ref_time{far, 1u << 31}));
  // Edges one wrap apart have the same REFID: only the coarse count separates them.
  const std::int64_t next = far + (1 << 24);
  CHECK(conv.convert({static_cast<std::uint32_t>(far) & 0xFF'FFFFu, 50'000},
                     window_of(next, 0.5, -77))
            ->period == next);
  // A sequence crossing the wrap, an edge every 0.3 s (3e6 periods).
  for (std::int64_t p = (1 << 24) - 3'000'000 * 3; p < (1 << 24) + 3'000'000 * 3; p += 3'000'000) {
    const auto e = conv.convert({static_cast<std::uint32_t>(p) & 0xFF'FFFFu, 7},
                                window_of(p, 7.0 / divisions, -77));
    REQUIRE(e.has_value());
    CHECK_EQ(e->period, p);
  }
}

// The classic ambiguity: the coarse clock places an edge near a reference edge in the
// neighbouring period. REFID's own low bits decide, so neither side is off by a period.
TEST_CASE("capture: an edge at a reference edge resolves on both sides of the boundary") {
  const tdc_converter conv(converter_config{divisions, 24, 15, 0});
  for (const std::int64_t n : {std::int64_t{1000}, std::int64_t{(1 << 24) - 1}}) {
    // 1 ps before the edge starting period n + 1; the window lies mostly after it, its
    // centre in period n + 1.
    const auto before = conv.convert({static_cast<std::uint32_t>(n) & 0xFF'FFFFu, 99'999},
                                     {(n + 1) * k_ticks - 1, 4});
    REQUIRE(before.has_value());
    CHECK_EQ(before->period, n);
    // 1 ps after it; the window mostly before, its centre in period n.
    const auto after = conv.convert({static_cast<std::uint32_t>(n + 1) & 0xFF'FFFFu, 1},
                                    {(n + 1) * k_ticks - 4, 5});
    REQUIRE(after.has_value());
    CHECK_EQ(after->period, n + 1);
    // Taking the period from the coarse count would put each a whole period off; the
    // same results with the window shifted wholly to the wrong side are refused instead.
    CHECK(conv.convert({static_cast<std::uint32_t>(n) & 0xFF'FFFFu, 99'999},
                       {(n + 1) * k_ticks + 1, 3})
              .error() == capture_error::coarse_mismatch);
    CHECK(conv.convert({static_cast<std::uint32_t>(n + 1) & 0xFF'FFFFu, 1},
                       {(n + 1) * k_ticks - 4, 3})
              .error() == capture_error::coarse_mismatch);
  }
}

TEST_CASE("capture: a fine time outside the coarse window is refused") {
  const tdc_converter conv(converter_config{divisions, 24, 15, 0});
  // Mid-period of 1000 against a window in 1001; against one 1000 periods off; one a
  // whole wrap off is indistinguishable and accepted at the window's period.
  CHECK(conv.convert({1000, 50'000}, window_of(1001, 0.5)).error() ==
        capture_error::coarse_mismatch);
  CHECK(conv.convert({1000, 50'000}, window_of(2000, 0.5)).error() ==
        capture_error::coarse_mismatch);
  CHECK(conv.convert({1000, 50'000}, window_of(1000 + (1 << 24), 0.5))->period == 1000 + (1 << 24));
  // The window's ends are inclusive: 1000.5 periods is exactly tick 15007.5.
  CHECK(conv.convert({1000, 50'000}, {15'007, 1}).has_value());
  CHECK(conv.convert({1000, 50'000}, {15'008, 1}).error() == capture_error::coarse_mismatch);
  CHECK(conv.convert({1000, 50'000}, {15'006, 1}).error() == capture_error::coarse_mismatch);
  CHECK(conv.convert({1000, 50'000}, {15'000, -1}).error() == capture_error::bad_window);
  CHECK(conv.convert({1000, 50'000}, {15'000, std::int64_t{1} << 29}).error() ==
        capture_error::bad_window);
  CHECK(conv.convert({1000, 50'000}, {std::int64_t{1} << 60, 1}).error() ==
        capture_error::bad_window);
  // The extremes the ranges allow (window and index-0 tick at opposite ends, the widest
  // span, 524288 periods wide) compute without overflow (the sanitizer presets check);
  // REFID 1000 occurs in each window, and the edge is placed there.
  constexpr std::int64_t edge = (std::int64_t{1} << 60) - 1;
  const tdc_converter low(converter_config{divisions, 24, 1024, -edge});
  const auto hi = low.convert({1000, 50'000}, {edge, (std::int64_t{1} << 29) - 1});
  REQUIRE(hi.has_value());
  CHECK_EQ(hi->period, std::int64_t{2'251'799'813'686'248}); // 1000 modulo 2^24
  CHECK_EQ(hi->period & 0xFF'FFFF, 1000);
  const auto lo = low.convert({1000, 50'000}, {-edge, (std::int64_t{1} << 29) - 1});
  REQUIRE(lo.has_value());
  CHECK_EQ(lo->period, 1000);
  CHECK(conv.convert({1u << 24, 5}, window_of(0, 0.0)).error() == capture_error::refid_range);
  CHECK(conv.convert({1000, divisions}, window_of(1000, 0.5)).error() == capture_error::stop_range);
}

TEST_CASE("capture: the code-density table learns a gain error and INL to its bound") {
  const auto& cal = trained();
  REQUIRE(cal.calibrated());
  CHECK_EQ(cal.count(), train_edges);
  const sim_tdc s = flawed();
  CHECK(std::fabs(cal.gain() - s.gain) < 3e-4);
  // Over a fine grid of true fractions, the error of the identity and of the table.
  double raw_max = 0, cal_max = 0, cal_ss = 0;
  constexpr int grid = 20'000;
  for (int j = 0; j < grid; ++j) {
    const double f = (j + 0.5) / grid;
    const std::uint32_t code = s.code(f);
    const double e_raw = code / double{divisions} - f;
    const double e_cal = static_cast<double>(cal.fraction(code)) * 0x1p-32 - f;
    raw_max = std::fmax(raw_max, std::fabs(e_raw));
    cal_max = std::fmax(cal_max, std::fabs(e_cal));
    cal_ss += e_cal * e_cal;
  }
  const double cal_rms = std::sqrt(cal_ss / grid);
  std::printf("code density, 2^24 edges: max error %.1f ps raw, %.1f ps calibrated "
              "(rms %.1f ps; bound %.1f ps), gain %.3e\n",
              raw_max / ps, cal_max / ps, cal_rms / ps, cal.statistical_bound() / ps, cal.gain());
  CHECK(raw_max > 150 * ps);
  CHECK(cal_max < cal.statistical_bound());
  CHECK(cal_rms < 0.6 / std::sqrt(static_cast<double>(train_edges)));
}

TEST_CASE("capture: the code-density table forgets by halving and skips bad codes") {
  code_density<16> c(density_config{1600, 64, 256});
  CHECK(!c.add(1600));
  CHECK_EQ(c.ignored(), 1u);
  // Halving carries odd counts from bin to bin: eight bins of one become four of one
  // (every other bin), so the cumulative sums stay within a count of half.
  code_density<16> odd(density_config{1600, 2, 8});
  for (std::uint32_t i = 0; i < 8; ++i)
    odd.add(i * 200);
  CHECK_EQ(odd.count(), 4u); // in bins 2, 6, 10 and 14
  odd.update();
  REQUIRE(odd.calibrated());
  // Code 600 opens bin 6: a quarter below it, and half a code of the bin's quarter.
  CHECK_EQ(odd.fraction(600), q32_one / 4 + (q32_one / 4 + 100) / 200);
  // Before min_count edges the identity stays (and update() keeps it).
  for (std::uint32_t i = 0; i < 32; ++i)
    c.add(i * 50);
  c.update();
  CHECK(!c.calibrated());
  CHECK_EQ(c.fraction(400), q32_one / 4);
  // Uniform codes: at 256 edges the histogram halves to 128, and the table is the identity
  // to within half a code.
  for (std::uint32_t i = 32; i < 256; ++i)
    c.add((i * 50) % 1600 + (i / 32) % 50);
  CHECK_EQ(c.count(), 128u);
  c.update();
  REQUIRE(c.calibrated());
  for (std::uint32_t code = 0; code < 1600; code += 97) {
    const double f = static_cast<double>(c.fraction(code)) * 0x1p-32;
    CHECK(std::fabs(f - (code + 0.5) / 1600) < 0.04);
  }
  // Every code now in the top bin: the table moves there after another update.
  for (int i = 0; i < 1000; ++i)
    c.add(1599);
  c.update();
  CHECK(c.fraction(1400) < q32_one / 10);
  CHECK(c.fraction(1599) > q32_one * 9 / 10);
}

TEST_CASE("capture: pps_phase's TDC path matches the counter path on whole counts") {
  pps_phase<24> counter(pps_config{10'000'000, 30e-9, 1e-4});
  pps_phase<24> tdc(pps_config{10'000'000, 30e-9, 1e-4});
  // A clock 2e-8 fast, an edge a second with a two-hour gap and a misnumbered edge.
  std::int64_t n = 123'456;
  for (std::int64_t k = 0; k < 40; ++k) {
    const std::int64_t sec = k < 20 ? k : k + 7200;
    const std::int64_t label = k == 30 ? sec + 1 : sec;
    const std::int64_t at = n + sec * 10'000'000 + sec / 5; // 0.2 counts a second
    const auto a = counter.add(static_cast<std::uint64_t>(at) & 0xFF'FFFFu, label, 1e-9);
    const auto b = tdc.add(ref_time{at, 0}, label, 1e-9);
    CHECK_EQ(a.valid, b.valid);
    CHECK_EQ(a.phase, b.phase);
    CHECK_EQ(a.valid, k != 30);
  }
  CHECK_EQ(tdc.refused(), 1u);
  // The fraction adds exactly its share of a period.
  pps_phase<24> f(pps_config{10'000'000, 0.0, 1e-4});
  f.add(ref_time{n, 0}, 0, std::nullopt);
  const auto s = f.add(ref_time{n + 10'000'000, 1u << 30}, 1, std::nullopt);
  REQUIRE(s.valid);
  CHECK_EQ(s.phase, 0.25 / 10e6);
  // And a misnumbered edge on the TDC path is refused, its fraction notwithstanding.
  CHECK(!f.add(ref_time{n + 20'000'000, 1u << 30}, 3, std::nullopt).valid);
  CHECK(f.add(ref_time{n + 20'000'000, 1u << 30}, 2, std::nullopt).valid);
}

TEST_CASE("capture: pps_phase says where a second begins, and takes a new delay") {
  pps_phase<24> p(pps_config{10'000'000, 50e-9, 1e-4});
  CHECK(!p.grid(7).has_value());
  p.add(ref_time{123, 1u << 31}, 7, std::nullopt);
  CHECK(p.grid(7) == ref_time{123, 1u << 31});
  CHECK(p.grid(9) == ref_time{20'000'123, 1u << 31});
  CHECK(p.grid(6) == ref_time{-9'999'877, 1u << 31});
  const auto old = p.add(ref_time{10'000'123, 1u << 31}, 8, std::nullopt);
  p.set_delay(80e-9);
  const auto now = p.add(ref_time{20'000'123, 1u << 31}, 9, std::nullopt);
  CHECK_EQ(old.phase, -50e-9);
  CHECK_EQ(now.phase, -80e-9);
  CHECK(p.grid(9) == ref_time{20'000'123, 1u << 31}); // the count did not move
}

// End to end: GNSS PPS edges (a clock 1e-9 fast sweeps the edge through 20 reference
// periods in 2000 s) through the flawed converter, its coarse window and pps_phase. With
// the table the residual is the converter's noise; without, the gain error and INL.
TEST_CASE("capture: the PPS channel through a calibrated converter has the noise's rms") {
  const auto& cal = trained();
  const sim_tdc s = flawed();
  const tdc_converter conv(converter_config{divisions, 24, 15, 0});
  pps_phase<24> with(pps_config{10'000'000, 0.0, 1e-4}), without(pps_config{10'000'000, 0.0, 1e-4});
  clocksim::normal_source rng(5);
  std::vector<double> ks, x_with, x_without;
  for (std::int64_t k = 0; k < 2000; ++k) {
    const double f0 = 0.3 + 0.01 * static_cast<double>(k); // 1e-9 of 1e7 periods a second
    const double w = std::floor(f0);
    const std::int64_t p = 987'654'321 + k * 10'000'000 + static_cast<std::int64_t>(w);
    const tdc_raw raw = s.capture(p, f0 - w, rng);
    const auto t1 = conv.convert(raw, window_of(p, f0 - w), cal);
    const auto t0 = conv.convert(raw, window_of(p, f0 - w));
    REQUIRE(t1.has_value());
    REQUIRE(t0.has_value());
    const auto a = with.add(*t1, k, std::nullopt), b = without.add(*t0, k, std::nullopt);
    REQUIRE(a.valid);
    REQUIRE(b.valid);
    ks.push_back(static_cast<double>(k));
    x_with.push_back(a.phase);
    x_without.push_back(b.phase);
  }
  const double r1 = rms(detrend(ks, x_with)), r0 = rms(detrend(ks, x_without));
  std::printf("PPS residual rms: %.1f ps calibrated, %.1f ps uncalibrated\n", r1 * 1e12, r0 * 1e12);
  // 20 ps of noise and the table's 10 ps rms (2^24 edges): 22 ps expected.
  CHECK(r1 > 18e-12);
  CHECK(r1 < 25e-12);
  CHECK(r0 > 50e-12);
}

TEST_CASE("capture: a clock-rate input's phase is exact and unwrapped from its period") {
  // 12 MHz on 10 MHz: the input period is 5/6 of a reference period.
  frequency_config c;
  c.period_num = 5;
  c.period_den = 6;
  c.max_offset = 1e-3;
  c.noise = 0.0;
  frequency_phase fp(c);
  // 7 periods = 8 input periods + 1/3 of a reference period.
  auto s = fp.add(ref_time{7, 0});
  REQUIRE(s.valid);
  CHECK_EQ(s.phase, (1.0 / 3.0) / 10e6);
  CHECK_EQ(s.edges, 0);
  // Exactly 6 input periods later: no change.
  s = fp.add(ref_time{12, 0});
  REQUIRE(s.valid);
  CHECK_EQ(s.edges, 6);
  CHECK_EQ(s.phase, (1.0 / 3.0) / 10e6);
  // 12 input periods and 0.004 periods later: within 1e-3 of 10 periods' worth.
  const auto quarter_ns = static_cast<std::uint32_t>(0.004 * 0x1p32);
  s = fp.add(ref_time{22, quarter_ns});
  REQUIRE(s.valid);
  CHECK_EQ(s.edges, 18);
  // 0.004 of a period was truncated to Q32 (an error under 2^-32 periods, 23 fs).
  CHECK(std::fabs(s.phase - (1.0 / 3.0 + 0.004) / 10e6) < 2.4e-17);
  // A change of 0.02 periods in 5 is beyond max_offset: refused, and the state kept.
  s = fp.add(ref_time{27, quarter_ns + static_cast<std::uint32_t>(0.02 * 0x1p32)});
  CHECK(!s.valid);
  CHECK(s.error == capture_error::out_of_bound);
  CHECK_EQ(fp.refused(), 1u);
  s = fp.add(ref_time{32, quarter_ns});
  REQUIRE(s.valid);
  CHECK_EQ(s.edges, 30);
  CHECK_EQ(s.segment, 0u);
}

TEST_CASE("capture: the frequency unwrap re-anchors when ambiguous or after a run of misses") {
  frequency_config c;
  c.period_num = 5;
  c.period_den = 6;
  c.max_offset = 0.05; // so 10.4 periods allow +-0.52: more than half an input period
  c.noise = 0.0;
  c.restart_after = 2;
  frequency_phase fp(c);
  REQUIRE(fp.add(ref_time{0, 0}).valid);
  // 10.4 periods: 12 input periods and +0.4, or 13 and -0.433; both within 0.52.
  auto s = fp.add(ref_time{10, static_cast<std::uint32_t>(0.4 * 0x1p32)});
  CHECK(s.valid);
  CHECK(s.error == capture_error::ambiguous);
  CHECK_EQ(s.segment, 1u);
  CHECK_EQ(s.edges, 0);
  CHECK_EQ(fp.ambiguous(), 1u);
  // 10 periods later exactly (12 input periods, bound 0.5 < P/2 + 0.42): continues.
  s = fp.add(ref_time{20, static_cast<std::uint32_t>(0.4 * 0x1p32)});
  CHECK(s.valid);
  CHECK(s.error == capture_error::none);
  CHECK_EQ(s.edges, 12);
  // Out of bound three times (restart_after = 2): two refusals, then a new segment.
  frequency_config tight = c;
  tight.max_offset = 1e-3;
  frequency_phase ft(tight);
  REQUIRE(ft.add(ref_time{0, 0}).valid);
  CHECK(!ft.add(ref_time{1, 1u << 30}).valid);
  CHECK(!ft.add(ref_time{1, 1u << 30}).valid);
  s = ft.add(ref_time{1, 1u << 30});
  CHECK(s.valid);
  CHECK_EQ(s.segment, 1u);
  CHECK(s.error == capture_error::out_of_bound);
  // A capture older than the last is refused, not unwrapped backwards.
  CHECK(!ft.add(ref_time{0, 0}).valid);
}

// A 12 MHz input 2e-7 slow against the reference, an edge picked about 300 times a
// second for 10 s through the converter with 20 ps rms noise, the picker's delay and the
// PIO window; a 1 s outage in the middle (ambiguous at 1e-6: a new segment).
TEST_CASE("capture: a picked clock-rate input unwraps with the converter's noise") {
  const sim_tdc s{0.0, 0.0, 0.0, 20 * ps, 0.0};
  const tdc_converter conv(converter_config{divisions, 24, 15, 0});
  frequency_config c;
  c.period_num = 5;
  c.period_den = 6;
  c.max_offset = 1e-6;
  c.noise = 1e-9;
  frequency_phase fp(c);
  clocksim::normal_source rng(9);
  const double y = 2e-7, period = (5.0 / 6.0) * (1 + y), phi0 = 0.123;
  std::vector<double> err;
  std::int64_t m_first = -1;
  std::uint32_t segment = 0;
  double anchor = 0; // the anchor edge's true position in the nominal input period
  for (int i = 0; i < 3000; ++i) {
    if (i >= 1500 && i < 1800)
      continue;                                        // the outage
    const double arm = i * 33'333.0 + 0.37 * i + 20.0; // periods
    const double m = std::ceil((arm + 0.15 - phi0) / period);
    const double t = phi0 + m * period; // the picked edge
    const double w = std::floor(t);
    const auto p = static_cast<std::int64_t>(w);
    const auto e = conv.convert(s.capture(p, t - w, rng),
                                {static_cast<std::int64_t>(arm * k_ticks), 2 * k_ticks});
    REQUIRE(e.has_value());
    const auto r = fp.add(*e);
    REQUIRE(r.valid);
    if (r.segment != segment || m_first < 0) {
      segment = r.segment;
      m_first = static_cast<std::int64_t>(m);
      anchor = std::fmod(t, 5.0 / 6.0);
    }
    CHECK_EQ(r.edges, static_cast<std::int64_t>(m) - m_first);
    // Reference minus input: n input periods take n P (1 + y) reference periods, so the
    // phase is the anchor's position plus n P y; what is left is this edge's noise.
    const double truth = (anchor + static_cast<double>(r.edges) * (5.0 / 6.0) * y) / ref_hz;
    err.push_back(r.phase - truth);
  }
  CHECK_EQ(segment, 1u);
  CHECK_EQ(fp.ambiguous(), 1u);
  CHECK_EQ(fp.refused(), 0u);
  const double r = rms(err);
  std::printf("clock-rate input phase rms %.2f ps over %zu samples\n", r * 1e12, err.size());
  CHECK(r > 19e-12);
  CHECK(r < 21.5e-12);
}

// One edge fanned out to a channel on each converter, each with 20 ps rms and its own
// delay: the skew is the difference of the delays, and the spread is sqrt(2) x 20 ps.
TEST_CASE("capture: the skew between two converters is calibrated from a common edge") {
  const sim_tdc a{0.0, 0.0, 0.0, 20 * ps, 0.0021}, b{0.0, 0.0, 0.0, 20 * ps, 0.0144};
  const tdc_converter conv(converter_config{divisions, 24, 15, 0});
  clocksim::normal_source rng(3);
  skew_calibration sk;
  for (int i = 0; i < 10'000; ++i) {
    const std::int64_t p = 5'000'000 + std::int64_t{i} * 1'000'003;
    const double f = rng.uniform() * 0.9 + 0.05;
    const auto ta = conv.convert(a.capture(p, f, rng), window_of(p, f));
    const auto tb = conv.convert(b.capture(p, f, rng), window_of(p, f));
    REQUIRE(ta.has_value());
    REQUIRE(tb.has_value());
    REQUIRE(sk.add(*ta, *tb));
  }
  const double skew = sk.skew().periods(), dev = sk.deviation();
  std::printf("skew %.2f ps (true 1230.00), deviation %.2f ps\n", skew / ps, dev / ps);
  CHECK(std::fabs(skew - 0.0123) < 1.2 * ps); // 4 sigma of the mean: 28.3 / 100 ps
  CHECK(std::fabs(dev / (std::sqrt(2.0) * 20 * ps) - 1) < 0.05);
  // An interval less the skew is the true interval.
  const auto t1 = conv.convert(a.capture(10'000, 0.5, rng), window_of(10'000, 0.5));
  const auto t2 = conv.convert(b.capture(10'100, 0.5, rng), window_of(10'100, 0.5));
  CHECK(std::fabs(interval(*t1, *t2, sk.skew()).periods() - 100) < 200 * ps);
  // A difference beyond 256 periods of the first is refused.
  CHECK(!sk.add(ref_time{0, 0}, ref_time{300, 0}));
}
