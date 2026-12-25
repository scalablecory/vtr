// The GPSDO HAT's twin (hat.hpp), part by part: the converter channel's coding, the EFC
// chain's arithmetic and filter, the board's temperatures and sensors, and the twin's
// events read back through gpsdo's capture path against its own truth; then each fault.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>

#include <vtr/clocksim/hat.hpp>
#include <vtr/gpsdo/capture.hpp>
#include <vtr/gpsdo/pps.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::clocksim;

namespace {

constexpr double ref_hz = 10e6;
const gpsdo::converter_config conv_cfg{100'000, 24, 15, 0};

// An event's time in OCXO reference periods since index 0, through the capture path.
std::optional<gpsdo::ref_time> convert(const hat_event& e) {
  const std::span<const std::uint8_t, 6> b(e.result);
  const auto raw = gpsdo::decode_result(b, conv_cfg);
  if (!raw)
    return std::nullopt;
  const auto t = gpsdo::tdc_converter(conv_cfg).convert(*raw, {e.earliest, e.span});
  if (!t)
    return std::nullopt;
  return *t;
}

const hat_event* find(const hat_second& s, hat_input in) {
  for (const auto& e : s.events())
    if (e.input == in)
      return &e;
  return nullptr;
}

// A HAT with its DACs at the voltage that puts the warm OCXO on frequency.
gpsdo_hat warm_hat(const hat_params& p, std::uint64_t seed) {
  gpsdo_hat h(p, seed);
  const double code = p.efc_nominal / p.efc.vref * 65536.0;
  h.write_dacs(static_cast<std::uint16_t>(code), 32768);
  return h;
}

} // namespace

TEST_CASE("hat: a converter channel codes the fraction through its gain and INL") {
  as6500_params p;
  as6500_channel ideal(p);
  CHECK_EQ(ideal.code(0.0), 0u);
  CHECK_EQ(ideal.code(0.5), 50'000u);
  CHECK_EQ(ideal.code(0.999999), 99'999u);
  p.gain = -1e-3;
  p.inl1 = 2e-4;
  as6500_channel bent(p);
  // At f = 1/4: (1 - 1e-3) 0.25 + 2e-4 sin(pi/2) = 0.24995 of the period.
  CHECK_EQ(bent.code(0.25), 24'995u);
  normal_source rng(1);
  // An edge 0.3 periods past period 2^24 + 5: REFID wraps to 5.
  const tdc_result r = ideal.capture((std::int64_t{1} << 24) + 5, 0.3, rng);
  CHECK_EQ(r.refid, 5u);
  CHECK_EQ(r.stop, 30'000u);
  const auto b = as6500_channel::bytes({0x123456, 0x01869F});
  CHECK(b == (std::array<std::uint8_t, 6>{0x12, 0x34, 0x56, 0x01, 0x86, 0x9F}));
  // The delay carries into the next period.
  p = {};
  p.offset = 0.8;
  const tdc_result late = as6500_channel(p).capture(7, 0.5, rng);
  CHECK_EQ(late.refid, 8u);
  CHECK_EQ(late.stop, 30'000u);
}

TEST_CASE("hat: the EFC chain sums the DACs by the resistor ratio through the RC") {
  efc_chain_params p;
  p.vref_noise = 0.0;
  p.noise = 0.0;
  p.offset = 0.0;
  p.vref_aging = 0.0;
  efc_chain c(p, 1);
  // a = 100 k / 101 k; the pin at coarse 32768 and fine 0 is a 2.048 V.
  const double a = 100e3 / 101e3;
  CHECK(std::fabs(c.weight(25.0) - a) < 1e-15);
  CHECK(std::fabs(c.nominal(32768, 0) - a * 2.048) < 1e-12);
  CHECK(std::fabs(c.nominal(0, 65535) - (1 - a) * 4.096 * 65535 / 65536) < 1e-12);
  // The coarse LSB and the fine LSB at the pin (notes_ocxo.md: 61.9 uV and 0.62 uV).
  CHECK(std::fabs((c.nominal(1, 0) - c.nominal(0, 0)) - 61.9e-6) < 0.05e-6);
  CHECK(std::fabs((c.nominal(0, 1) - c.nominal(0, 0)) - 0.62e-6) < 0.005e-6);
  // tau = (47 k + 1 k || 100 k) 440 nF = 21.1 ms.
  CHECK(std::fabs(c.tau() - (47e3 + 1e3 * 100e3 / 101e3) * 440e-9) < 1e-15);
  // From 0 V (power-up) a step to 2.048 V: the first second's average misses tau of it.
  const double target = a * 2.048;
  const double avg = c.step(1.0, 32768, 0, 25.0);
  const double want = target * (1 - c.tau() * (1 - std::exp(-1.0 / c.tau())));
  CHECK(std::fabs(avg - want) < 1e-12);
  CHECK(std::fabs(c.step(1.0, 32768, 0, 25.0) - target) < 1e-12); // settled (e^-47)
  // The reference's tempco moves the pin ratiometrically: 2 ppm/K x 10 K x 2.03 V.
  efc_chain warm(p, 1);
  warm.step(1.0, 32768, 0, 35.0);
  CHECK(std::fabs(warm.step(1.0, 32768, 0, 35.0) - target * (1 + 2e-5)) < 1e-12);
  // The ratio's tempco: Rc up 25 ppm/K, Rf flat, 10 K: a falls by a (1 - a) 2.5e-4.
  efc_chain_params pr = p;
  pr.r_tempco_coarse = 25e-6;
  efc_chain r(pr, 1);
  CHECK(std::fabs(r.weight(35.0) - (a - a * (1 - a) * 2.5e-4)) < 1e-9);
}

TEST_CASE("hat: the EFC chain's noise has the configured rms and clamps at the limits") {
  efc_chain_params p;
  p.vref_aging = 0.0;
  p.offset = 0.0;
  efc_chain c(p, 2);
  const double target = c.nominal(35'000, 32'768);
  c.step(1.0, 35'000, 32'768, 25.0);
  double s = 0, s2 = 0;
  const int n = 20000;
  for (int i = 0; i < n; ++i) {
    const double d = c.step(1.0, 35'000, 32'768, 25.0) - target;
    s += d;
    s2 += d * d;
  }
  const double rms = std::sqrt(s2 / n - (s / n) * (s / n));
  // Pin noise and the reference's, ratiometric at the pin voltage.
  const double want = std::hypot(p.noise, p.vref_noise * target);
  std::printf("EFC noise %.3g V rms (want %.3g)\n", rms, want);
  CHECK(std::fabs(rms / want - 1) < 0.03); // 3 sigma of the estimate is 1.5%
  CHECK(std::fabs(s / n) < 4 * want / std::sqrt(n));
  // The OCXO's input limit: full-scale coarse plus fine would be 4.096 V.
  efc_chain top(p, 3);
  top.step(1.0, 65535, 65535, 25.0);
  CHECK(top.step(1.0, 65535, 65535, 25.0) <= p.v_max);
}

TEST_CASE("hat: board temperatures lag the ambient and the TMP117 reads to its LSB") {
  thermal_params p;
  p.ocxo = {10.0, 100.0};
  board_thermal t(p);
  CHECK_EQ(t.temperature(hat_sensor::ocxo), 25.0);
  for (int i = 0; i < 100; ++i)
    t.step(1.0);
  // One time constant: 1 - 1/e of the 10 K rise.
  CHECK(std::fabs(t.temperature(hat_sensor::ocxo) - (25.0 + 10.0 * (1 - std::exp(-1.0)))) < 1e-9);
  CHECK(t.add_step(150.0, 3.0));
  for (int i = 0; i < 2000; ++i)
    t.step(1.0);
  CHECK(std::fabs(t.temperature(hat_sensor::ocxo) - 38.0) < 1e-6);
  CHECK(std::fabs(t.ambient(149.0) - 25.0) < 1e-12);
  // A swing is a sinusoid of its period.
  thermal_params ps;
  ps.swing = 2.0;
  ps.swing_period = 400.0;
  board_thermal sw(ps);
  CHECK(std::fabs(sw.ambient(100.0) - 27.0) < 1e-9);
  CHECK(std::fabs(sw.ambient(300.0) - 23.0) < 1e-9);
  // TMP117: 7.8125 m°C per LSB, rounded; offset added; two's complement below 0.
  normal_source rng(1);
  CHECK_EQ(tmp117_read({}, 25.0, rng), 3200);
  CHECK_EQ(tmp117_read({}, 25.004, rng), 3201);
  CHECK_EQ(tmp117_read({0.1, 0.0}, 25.0, rng), 3213);
  CHECK_EQ(tmp117_read({}, -1.0, rng), -128);
  CHECK_EQ(tmp117_celsius(3200), 25.0);
}

// The GNSS PPS event, read through decode_result and tdc_converter, is the edge's OCXO
// time: (k + emitted error + x_o) less the channel's delay, to the converter's noise; the
// qErr removes the receiver's sawtooth, leaving its noise.
TEST_CASE("hat: the GNSS PPS event is the edge's OCXO time and qErr removes the sawtooth") {
  hat_params p = hat_defaults();
  p.receiver.noise = 0.0; // the sawtooth alone
  p.receiver.qerr_noise = 0.0;
  gpsdo_hat h = warm_hat(p, 3);
  const double delay = p.tdc[0].offset / ref_hz;
  double max_err = 0, max_saw = 0, max_corrected = 0;
  for (int s = 0; s < 2000; ++s) {
    const hat_second& r = h.step();
    REQUIRE(r.pps);
    REQUIRE(r.qerr_valid);
    const hat_event* e = find(r, hat_input::gnss_pps);
    REQUIRE(e != nullptr);
    const auto t = convert(*e);
    REQUIRE(t.has_value());
    const double got = (*t - gpsdo::ref_time{r.second * 10'000'000, 0}).periods() / ref_hz;
    const double want = r.truth.pps_error + r.truth.ocxo_phase + delay;
    max_err = std::fmax(max_err, std::fabs(got - want));
    const double saw = r.truth.pps_error - p.receiver.bias; // in [0, one tick)
    max_saw = std::fmax(max_saw, saw);
    CHECK(saw >= 0.0);
    max_corrected = std::fmax(max_corrected, std::fabs(saw + r.qerr));
  }
  std::printf("PPS: %.1f ps from truth at most; sawtooth to %.2f ns, %.3g s after qErr\n",
              max_err * 1e12, max_saw * 1e9, max_corrected);
  CHECK(max_err < 150e-12); // 20 ps rms (5 sigma), 20 ps INL, 50 ps of gain error
  CHECK(max_saw > 0.9 * p.receiver.clock_period);
  CHECK(max_saw < p.receiver.clock_period);
  CHECK(max_corrected < 1e-15);
}

// The TCXO's picked edges, unwrapped by frequency_phase, follow the OCXO-TCXO phase.
TEST_CASE("hat: the picked TCXO edges unwrap to the true OCXO-TCXO phase") {
  hat_params p = hat_defaults();
  gpsdo_hat h = warm_hat(p, 4);
  gpsdo::frequency_config fc;
  fc.period_num = 5;
  fc.period_den = 6;
  fc.max_offset = 2e-6;
  fc.noise = 1e-9;
  gpsdo::frequency_phase fp(fc);
  double first_phase = 0, first_truth = 0, max_err = 0;
  int refused = 0, picks = 0;
  bool started = false;
  for (int s = 0; s < 600; ++s) {
    const hat_second& r = h.step();
    double last = 0;
    bool any = false;
    for (const auto& e : r.events()) {
      if (e.input != hat_input::tcxo)
        continue;
      ++picks;
      const auto t = convert(e);
      REQUIRE(t.has_value());
      const auto ph = fp.add(*t);
      refused += ph.valid ? 0 : 1;
      CHECK_EQ(ph.segment, 0u);
      last = ph.phase;
      any = ph.valid;
    }
    REQUIRE(any);
    // The last pick is 5 ms before the second's end: the truth then, by the mean rates.
    const double truth = (r.truth.ocxo_phase - 0.005 * r.truth.ocxo_frequency) -
                         (r.truth.tcxo_phase - 0.005 * r.truth.tcxo_frequency);
    if (!started) {
      first_phase = last;
      first_truth = truth;
      started = true;
    }
    max_err = std::fmax(max_err, std::fabs((last - first_phase) - (truth - first_truth)));
  }
  std::printf("TCXO: %d picks, %d refused, %.1f ps from truth at most\n", picks, refused,
              max_err * 1e12);
  CHECK_EQ(picks, 600 * 100);
  CHECK_EQ(refused, 0);
  CHECK(max_err < 200e-12); // two edges' noise and INL, and the gain error's 50 ps
}

// A 3 K ambient step, settled: the OCXO moves by its tempco at its flank (3 K x 2e-11)
// and by the reference's 2 ppm/K of the pin voltage at the EFC gain; the TMP117 at the
// OCXO reads the 3 K. The noise is averaged out over an hour on either side.
TEST_CASE("hat: an ambient step moves the OCXO by its tempco and the reference's") {
  hat_params p = hat_defaults();
  p.ocxo.warmup_amplitude = 0.0;
  p.ocxo.drift = 0.0;
  p.ocxo.flicker_fm = 0.0;
  p.ocxo.noise = {0.0, 1e-26, 0.0, 0.0};
  p.efc.vref_aging = 0.0;
  gpsdo_hat h = warm_hat(p, 10);
  auto settle = [&] {
    for (int s = 0; s < 4 * 3600; ++s)
      h.step();
    double y = 0, t = 0;
    for (int s = 0; s < 3600; ++s) {
      const hat_second& r = h.step();
      y += r.truth.ocxo_frequency;
      t += tmp117_celsius(r.tmp117[0]);
    }
    return std::array<double, 2>{y / 3600, t / 3600};
  };
  const auto before = settle();
  CHECK(h.thermal().add_step(h.thermal().time(), 3.0));
  const auto after = settle();
  const double v = h.last().truth.efc_voltage;
  const double want = 3.0 * (p.ocxo.temp_coeff + p.efc.vref_tempco * v * p.efc_gain);
  std::printf("ambient +3 K: OCXO %+.3g (want %+.3g), sensor %+.3f K\n", after[0] - before[0], want,
              after[1] - before[1]);
  CHECK(std::fabs((after[0] - before[0]) - want) < 0.02 * want);
  CHECK(std::fabs((after[1] - before[1]) - 3.0) < 0.01);
}

TEST_CASE("hat: the twin is deterministic for a seed and differs across seeds") {
  const hat_params p = hat_defaults();
  gpsdo_hat a = warm_hat(p, 7), b = warm_hat(p, 7), c = warm_hat(p, 8);
  bool same = true, differ = false;
  for (int s = 0; s < 50; ++s) {
    const hat_second& ra = a.step();
    const hat_second& rb = b.step();
    const hat_second& rc = c.step();
    same = same && ra.count == rb.count && ra.tmp117 == rb.tmp117 && ra.qerr == rb.qerr;
    for (std::size_t i = 0; i < ra.count && i < rb.count; ++i)
      same = same && ra.event[i].result == rb.event[i].result;
    differ = differ || ra.truth.ocxo_phase != rc.truth.ocxo_phase;
  }
  CHECK(same);
  CHECK(differ);
}

TEST_CASE("hat: outages, time jumps, converter faults and an OCXO step reach the firmware") {
  hat_params p = hat_defaults();
  p.ocxo.warmup_amplitude = 0.0; // a warm unit: its frequency moves only by its noise
  gpsdo_hat h = warm_hat(p, 9);
  REQUIRE(h.receiver().add_outage(11, 14)); // no edges for seconds 11, 12 and 13
  CHECK(h.receiver().add_jump(20, 250e-9));
  for (int s = 0; s < 30; ++s) {
    const hat_second& r = h.step();
    const bool out = r.second >= 11 && r.second < 14;
    CHECK(r.pps == !out);
    CHECK((find(r, hat_input::gnss_pps) != nullptr) == !out);
    if (r.second == 19 || r.second == 20) {
      // The edge's error moves by the jump (and a fresh noise and sawtooth sample).
      const double e = r.truth.pps_error - p.receiver.bias;
      CHECK(r.second == 19 ? std::fabs(e) < 100e-9 : std::fabs(e - 250e-9) < 100e-9);
    }
  }
  // A stuck converter repeats each channel's last result; an empty one reads all ones.
  const hat_second before = h.step();
  const hat_event* pps_before = find(before, hat_input::gnss_pps);
  REQUIRE(pps_before != nullptr);
  const auto stuck_bytes = pps_before->result;
  h.set_converter_fault(1, converter_fault::stuck);
  const hat_second& st = h.step();
  CHECK(find(st, hat_input::gnss_pps)->result == stuck_bytes);
  // ... and the capture path refuses it (REFID is a second's periods behind the window).
  CHECK(!convert(*find(st, hat_input::gnss_pps)).has_value());
  // TDC2 is unaffected.
  CHECK(convert(*find(st, hat_input::ocxo_pps)).has_value());
  h.set_converter_fault(1, converter_fault::empty);
  const hat_second& em = h.step();
  const std::span<const std::uint8_t, 6> eb(find(em, hat_input::gnss_pps)->result);
  CHECK(gpsdo::decode_result(eb, conv_cfg).error() == gpsdo::capture_error::empty);
  h.set_converter_fault(1, converter_fault::none);
  CHECK(convert(*find(h.step(), hat_input::gnss_pps)).has_value());
  // An OCXO frequency step of 1e-9 shows in the next second's frequency.
  const double y0 = h.step().truth.ocxo_frequency;
  h.ocxo_frequency_step(1e-9);
  const double y1 = h.step().truth.ocxo_frequency;
  CHECK(std::fabs((y1 - y0) - 1e-9) < 2e-10); // white FM 3e-11, flicker 5e-12, warm-up
}
