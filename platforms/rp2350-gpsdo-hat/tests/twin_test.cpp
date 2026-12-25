// The GPSDO HAT firmware on its simulated twin (plan/adhoc/gpsdo-hat.md item F4): the
// composition of firmware.hpp, with its drivers, its receiver and host protocols, from
// power-on to lock and through each fault, every second through the drivers' register
// models on simulated buses, behind which the L8 clock model runs the HAT (twin.hpp).
//
// The bounds are the L8 loop's (clocksim's hat_loop_test): each from the model's own
// figures or the profile's error budget, the margin stated where it is set. Each scenario
// starts from power-on with its own fixed seed.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "twin.hpp"
#include <vtr/hatproto/frame.hpp>
#include <vtr/hatproto/payloads.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::gpsdo_hat;
using clocksim::hat_params;
using twin::rig;

namespace {

constexpr double ref_hz = 10e6;

// The hardware: the HAT as designed (hat_defaults()), with a salvaged OCXO whose EFC gain
// is 15% below the 1 ppm/V the firmware assumes.
hat_params hardware() {
  hat_params p = clocksim::hat_defaults();
  p.efc_gain = 0.85e-6;
  return p;
}

// The unit's calibration as the firmware stores it: the PPS channel's delay (the twin's
// receiver bias and TDC1.1's delay, as a calibration against a reference would find), and
// the stored coarse centre from the factory's EFC voltage, 20 mV off (a year's aging,
// 1.7e-8 at the true gain: beyond the recentring trigger, so the coarse DAC has to move).
firmware_config unit_config(const hat_params& p) {
  firmware_config c;
  c.pps_delay = p.receiver.bias + p.tdc[0].offset / ref_hz;
  const double a = c.coarse_weight;
  const double v = p.efc_nominal + 20e-3;
  c.coarse_centre =
      std::llround((v - (1 - a) * p.efc.vref * 32768.0 / 65536.0) / (a * p.efc.vref) * 65536.0);
  return c;
}

std::unique_ptr<rig> power_on(std::uint64_t seed, const hat_params& p = hardware()) {
  return std::make_unique<rig>(p, seed, unit_config(p));
}

double rms(const std::vector<double>& v) {
  double s = 0;
  for (const double x : v)
    s += x * x;
  return std::sqrt(s / static_cast<double>(v.size()));
}
double mean(const std::vector<double>& v) {
  double s = 0;
  for (const double x : v)
    s += x;
  return s / static_cast<double>(v.size());
}

double ocxo_avar(const hat_params& p, double tau) {
  return p.ocxo.noise.q1 / tau + p.ocxo.flicker_fm * p.ocxo.flicker_fm + p.ocxo.noise.q2 * tau / 3;
}

// The predicted lock time (hat_loop_test): the warm-up's decay below warmup_drift, a
// minute of sampling, ten acquisition time constants and the lock dwell.
double predicted_lock(const hat_params& p, const gpsdo::discipline_config& c) {
  const double a = p.ocxo.warmup_amplitude, t = p.ocxo.warmup_time;
  const double warm = t * std::log(a * std::expm1(600.0 / t) / (600.0 * c.warmup_drift));
  return warm + 60.0 + 10 * c.tc_acquire + c.lock_dwell;
}

// The steady phase rms: the receiver's white PM averaged over the loop time constant and
// the OCXO's wander left within it.
double predicted_rms(const hat_params& p, const gpsdo::discipline_config& c) {
  const double t = c.tc_lock;
  return std::sqrt(c.measurement_variance / (2 * t) + t * t * ocxo_avar(p, t) / 3);
}

gpsdo::discipline_config loop() { return loop_config(unit_config(hardware())); }

constexpr int lock_run = 3 * 3600;

// Power-on to the end of lock_run; the second it first locked.
std::int64_t run_to_lock(rig& r) {
  std::int64_t locked_at = -1;
  for (int s = 0; s < lock_run; ++s)
    if (r.step().loop.m == gpsdo::mode::lock && locked_at < 0)
      locked_at = s;
  return locked_at;
}

// The host's frames decoded: every one must pass the CRC.
struct host_capture {
  std::size_t frames = 0, epochs = 0, hellos = 0, bad = 0;
  hatproto::epoch last{};
};
host_capture decode_frames(const std::vector<std::vector<std::byte>>& frames) {
  host_capture h;
  hatproto::frame_decoder dec;
  for (const auto& f : frames) {
    std::span<const std::byte> in(f);
    bool got = false;
    while (const auto v = dec.next(in)) {
      got = true;
      ++h.frames;
      if (v->type == hatproto::frame_type::epoch) {
        hatproto::epoch e;
        if (hatproto::decode(v->payload, e))
          ++h.epochs, h.last = e;
        else
          ++h.bad;
      } else if (v->type == hatproto::frame_type::hello) {
        ++h.hellos;
      }
    }
    if (!got)
      ++h.bad;
  }
  return h;
}

std::size_t count_prefix(const std::vector<std::string>& v, std::string_view p) {
  std::size_t n = 0;
  for (const auto& s : v)
    n += s.starts_with(p) ? 1 : 0;
  return n;
}

} // namespace

TEST_CASE("twin: boot brings every device up through its driver") {
  auto r = power_on(11);
  CHECK(r->fw.up());
  CHECK(r->b.ocxo_on);
  CHECK_EQ(r->b.rstidx_releases, 1u);
  // Both DACs hold the stored centre (fine at mid-scale, 32767.5 sigma-delta'd to 32767),
  // each written once, in mode 0.
  CHECK_EQ(r->b.dac_model[0].latch,
           static_cast<std::uint16_t>(unit_config(hardware()).coarse_centre));
  CHECK_EQ(r->b.dac_model[1].latch, 32767u);
  for (const auto& d : r->b.dac_model) {
    CHECK_EQ(d.updates, 1u);
    CHECK_EQ(d.wrong_mode, 0u);
    CHECK_EQ(d.odd_words, 0u);
  }
  // Both converters configured and measuring, never touched within tPOR.
  for (const auto& t : r->b.tdc_model) {
    CHECK(t.measuring);
    CHECK_EQ(t.wrong_mode, 0u);
    CHECK_EQ(t.early, 0u);
  }
  // The three sensors converting once a second, eight averages (MOD 00, CONV 100, AVG 01).
  for (const auto& s : r->b.sensor_model)
    CHECK_EQ(s.reg(0x01) & 0x0FE0u, 0x0220u);
  // The host heard hello first.
  const host_capture h = decode_frames(r->b.frames);
  CHECK_EQ(h.hellos, 1u);
  CHECK_EQ(h.frames, 1u);
}

TEST_CASE("twin: the OCXO waits for the Pi, and the loop for the OCXO") {
  const hat_params p = hardware();
  rig r(p, 12, unit_config(p));
  // A board whose Pi has not booted: a second rig would be needed to start unpowered, so
  // this checks the gate on a fresh firmware over the same board.
  r.b.pi_booted = false;
  r.b.ocxo_on = false;
  firmware<twin::board> fw(r.b, unit_config(p));
  fw.start();
  CHECK(!r.b.ocxo_on);
  CHECK(!fw.running());
  const auto& rep = fw.end_second();
  CHECK_EQ(rep.second, 0);
  r.b.pi_booted = true;
  fw.end_second();
  CHECK(r.b.ocxo_on);
  CHECK(fw.running());
}

TEST_CASE("twin: from power-on the composition warms, acquires and locks within the theory") {
  auto r = power_on(31);
  const std::int64_t locked_at = run_to_lock(*r);
  const hat_params p = hardware();
  const gpsdo::discipline_config c = loop();
  const double pred = predicted_lock(p, c);
  const auto& act = r->fw.core().actuator();
  std::printf("lock at %lld s (predicted %.0f s); codes %u / %u, ratio %.3f +/- %.3f after %llu "
              "steps; %llu edges, %llu refused, %llu unpaired, %llu windows discarded\n",
              static_cast<long long>(locked_at), pred, r->hat.coarse_code(), r->hat.fine_code(),
              act.ratio(), act.ratio_sigma(), static_cast<unsigned long long>(act.steps()),
              static_cast<unsigned long long>(r->fw.core().counters().edges),
              static_cast<unsigned long long>(r->fw.core().counters().refused),
              static_cast<unsigned long long>(r->fw.counters().unpaired),
              static_cast<unsigned long long>(r->b.discarded));
  REQUIRE(locked_at > 0);
  CHECK(locked_at >= c.warmup_min + c.lock_dwell);
  CHECK(static_cast<double>(locked_at) < pred + p.ocxo.warmup_time);
  CHECK(r->fw.core().loop().current_mode() == gpsdo::mode::lock);
  // Every result reached the firmware and found its window: no FIFO overflowed, no PPS
  // was refused, every qErr was taken.
  CHECK_EQ(r->dropped, 0u);
  CHECK_EQ(r->fw.counters().unpaired, 0u);
  CHECK_EQ(r->fw.counters().drain_errors, 0u);
  CHECK_EQ(r->fw.core().counters().pps_refused, 0u);
  CHECK_EQ(r->fw.core().counters().pps_used, static_cast<std::uint64_t>(lock_run));
  CHECK_EQ(r->fw.receiver().counters().qerr, static_cast<std::uint64_t>(lock_run));
  CHECK_EQ(r->fw.receiver().counters().rejected, 0u);
  // The warm-up's calibration step taught the actuator the true ratio within 3 sigma.
  const double a = r->hat.efc().weight(r->hat.last().truth.temperature[2]);
  const double truth = a / (1 - a) * (1 + p.efc.coarse_gain) / (1 + p.efc.fine_gain);
  CHECK(act.ratio_updates() >= 1);
  CHECK(std::fabs(act.ratio() - truth) < 3 * act.ratio_sigma());
  // The host: hello, then one epoch frame and one $PVTRT a second, the last in lock.
  const host_capture h = decode_frames(r->b.frames);
  CHECK_EQ(h.bad, 0u);
  CHECK_EQ(h.hellos, 1u);
  CHECK_EQ(h.epochs, static_cast<std::size_t>(lock_run));
  CHECK(h.last.mode == hatproto::mode::lock);
  CHECK((h.last.edges & hatproto::edge::gnss) != 0);
  CHECK((h.last.edges & hatproto::edge::ocxo) != 0);
  CHECK_EQ(h.last.tai_seconds,
           static_cast<std::int64_t>(r->gps_base) + lock_run + tai_minus_gps_1970);
  CHECK_EQ(count_prefix(r->b.text, "$PVTRT,"), static_cast<std::size_t>(lock_run));
  CHECK(count_prefix(r->b.text, "$PVTRS,") >= static_cast<std::size_t>(lock_run / 10));
  CHECK(r->b.text.back().starts_with("$PVTRS,L,3,15,") || r->b.text.back().starts_with("$PVTRT,"));
  // The GNSS edge's reported offset from ensemble time is within the receiver's noise.
  std::printf("last epoch: gnss %.3f ns, ocxo %.3f ns, uncertainty %.3f ns; OCXO member %.3f ns\n",
              static_cast<double>(h.last.gnss_offset) / 65536.0,
              static_cast<double>(h.last.ocxo_offset) / 65536.0,
              static_cast<double>(h.last.time_sigma) / 65536.0,
              static_cast<double>(h.last.members[0].phase) / 65536.0);
  CHECK(std::fabs(static_cast<double>(h.last.gnss_offset) / 65536e9) < 4 * p.receiver.noise);
}

TEST_CASE("twin: locked, the phase against true time is within the budget's averaging") {
  auto r = power_on(32);
  REQUIRE(run_to_lock(*r) > 0);
  const hat_params board = hardware();
  const gpsdo::discipline_config c = loop();
  std::vector<double> err;
  bool stayed = true;
  // The ensemble alongside (started at the lock, two hours before): its estimate of the
  // OCXO against GNSS against the truth, within 3 sigma of its own covariance. Its TCXO
  // member is weighted as untrained (config.hpp, the L8 finding): with the table's 46 h
  // of training not done, a 20 ps weighting would over-trust it.
  // What the board tells its host, epoch's good_to(), against the same truth.
  int inside = 0, promised = 0;
  for (int k = 0; k < 4 * 3600; ++k) {
    r->b.frames.clear();
    const second_report& rep = r->step();
    stayed = rep.loop.m == gpsdo::mode::lock && stayed;
    err.push_back(r->error());
    const double truth = r->error() - r->fw.core().loop().output_offset();
    inside += rep.ensemble_valid && std::fabs(rep.ensemble.phase - truth) <
                                        3 * std::sqrt(rep.ensemble.covariance(0, 0))
                  ? 1
                  : 0;
    const hatproto::epoch told = decode_frames(r->b.frames).last;
    promised += std::fabs(rep.ensemble.phase - truth) <= told.good_to().seconds() ? 1 : 0;
  }
  std::printf("ensemble: %d of %zu s within 3 sigma, %d within the host's good_to\n", inside,
              err.size(), promised);
  CHECK(inside >= static_cast<int>(0.99 * static_cast<double>(err.size())));
  CHECK(promised >= static_cast<int>(0.95 * static_cast<double>(err.size())));
  const double pred = predicted_rms(board, c);
  const double e = rms(err), m = mean(err);
  const double n_eff = static_cast<double>(err.size()) / (2 * c.tc_lock);
  std::printf("locked 4 h: phase rms %.2f ns (predicted %.2f ns), mean %.2f ns (3 sigma %.2f ns)\n",
              e * 1e9, pred * 1e9, m * 1e9, 3 * pred / std::sqrt(n_eff) * 1e9);
  CHECK(stayed);
  // A factor of two covers the prediction's independence assumption and the steering's
  // lag; the budget's per-pulse receiver error is 13.6 ns.
  CHECK(e < 2 * pred);
  CHECK(e < board.receiver.noise);
  // No bias: the qErr each $PSTMPPSDATA carried was applied (without it the sawtooth's
  // mean, half a 15.3 ns tick, would remain).
  CHECK(std::fabs(m) < 3 * pred / std::sqrt(n_eff));
}

TEST_CASE("twin: a two-hour GNSS outage drifts within the filter's 3 sigma and recovers") {
  auto r = power_on(33);
  REQUIRE(run_to_lock(*r) > 0);
  REQUIRE(r->fw.core().loop().current_mode() == gpsdo::mode::lock);
  const double start = r->error();
  const double bound = 3 * r->fw.core().loop().holdover_sigma(7200.0);
  const std::int64_t k = r->hat.now() + 1;
  REQUIRE(r->hat.receiver().add_outage(k, k + 7200));
  r->b.text.clear();
  bool entered = false;
  for (int s = 0; s < 7200; ++s)
    entered = r->step().loop.m == gpsdo::mode::holdover || entered;
  const double drift = r->error() - start;
  std::printf("holdover 2 h: drift %.1f ns (3 sigma %.1f ns)\n", drift * 1e9, bound * 1e9);
  CHECK(entered);
  CHECK(std::fabs(drift) < bound);
  // The host was told: no fix, no satellites, holdover, and the no-PPS alarm (bit 1).
  CHECK(count_prefix(r->b.text, "$PVTRS,L,1,00,") >= 1);
  CHECK(count_prefix(r->b.text, "$PVTRS,H,1,00,") >= 1);
  for (const auto& t : r->b.text)
    if (t.starts_with("$PVTRS,H,")) {
      std::printf("outage status: %s", t.c_str());
      CHECK(t.find(",00000002*") != std::string::npos);
      break;
    }
  bool stepped = false;
  int to_lock = -1;
  for (int s = 0; s < 3 * 3600; ++s) {
    const auto& rep = r->step();
    stepped = stepped || rep.loop.phase_step != 0.0;
    if (rep.loop.m == gpsdo::mode::lock && to_lock < 0)
      to_lock = s;
  }
  CHECK(!stepped);
  CHECK(to_lock > 0);
  CHECK(r->fw.core().loop().current_mode() == gpsdo::mode::lock);
  CHECK(std::fabs(r->error()) < 2 * predicted_rms(hardware(), loop()) * 3);
}

TEST_CASE("twin: a receiver time jump is quarantined, then followed without a phase step") {
  auto r = power_on(34);
  REQUIRE(run_to_lock(*r) > 0);
  const double jump = 300e-9;
  REQUIRE(r->hat.receiver().add_jump(r->hat.now() + 1, jump));
  bool saw_step = false, stepped = false;
  double max_freq = 0;
  for (int s = 0; s < 3 * 3600; ++s) {
    const auto& rep = r->step();
    saw_step = saw_step || rep.loop.last_fault == gpsdo::fault::step;
    stepped = stepped || rep.loop.phase_step != 0.0;
    max_freq = std::fmax(max_freq, std::fabs(rep.loop.frequency));
  }
  const double pred = predicted_rms(hardware(), loop());
  std::printf("jump: settled %.1f ns from the new GNSS time, max frequency %.3g\n",
              (r->error() + jump) * 1e9, max_freq);
  CHECK(saw_step);
  CHECK(!stepped);
  CHECK(r->fw.core().loop().current_mode() == gpsdo::mode::lock);
  CHECK(std::fabs(r->error() + jump) < 3 * 2 * pred);
  const gpsdo::discipline_config c = loop();
  CHECK(max_freq < 2 * jump / c.tc_recovery);
  CHECK(max_freq < c.recovery_max_freq);
}

// TDC1 (the GNSS PPS and the TCXO) stuck for ten minutes, then empty for ten: a stuck
// converter's results reach the firmware and the coarse window refuses each; an empty one
// gives none, and its windows are discarded at each second's end. Either way nothing
// reaches the filter; the loop holds over and recovers when the converter returns.
TEST_CASE("twin: a stuck or empty converter is refused, held over and recovered") {
  auto r = power_on(35);
  REQUIRE(run_to_lock(*r) > 0);
  const auto& n = r->fw.core().counters();
  const std::uint64_t refused0 = n.pps_refused, used0 = n.pps_used;
  const double start = r->error();
  r->hat.set_converter_fault(1, clocksim::converter_fault::stuck);
  bool held = false;
  for (int s = 0; s < 600; ++s)
    held = r->step().loop.m == gpsdo::mode::holdover || held;
  const std::uint64_t refused = n.pps_refused - refused0;
  r->hat.set_converter_fault(1, clocksim::converter_fault::empty);
  const std::uint64_t discarded0 = r->b.discarded;
  for (int s = 0; s < 600; ++s)
    held = r->step().loop.m == gpsdo::mode::holdover || held;
  const double bound = 3 * r->fw.core().loop().holdover_sigma(1200.0);
  std::printf("stuck then empty converter: %llu PPS refused, %llu windows discarded, drift %.1f ns "
              "(3 sigma %.1f ns)\n",
              static_cast<unsigned long long>(refused),
              static_cast<unsigned long long>(r->b.discarded - discarded0),
              (r->error() - start) * 1e9, bound * 1e9);
  CHECK_EQ(refused, 600u);
  CHECK_EQ(n.pps_used, used0);
  CHECK(held);
  // Every window of TDC1's inputs in the empty ten minutes was left unpaired: the GNSS
  // PPS's, the TCXO's 100 and CLK_OUT's 10 a second.
  CHECK_EQ(r->b.discarded - discarded0, 600u * (1 + 100 + 10));
  CHECK(std::fabs(r->error() - start) < bound + 4 * predicted_rms(hardware(), loop()));
  r->hat.set_converter_fault(1, clocksim::converter_fault::none);
  for (int s = 0; s < 2 * 3600; ++s)
    r->step();
  CHECK(r->fw.core().loop().current_mode() == gpsdo::mode::lock);
}

// A converter whose supply alone went away comes back measuring nothing, and says nothing. It
// costs the second in which it happened, and no more: the firmware asks, and starts it again.
TEST_CASE("twin: a converter that lost its settings is started again at that second's end") {
  auto r = power_on(38);
  for (int s = 0; s < 60; ++s)
    r->step();
  const auto& n = r->fw.core().counters();
  for (unsigned i = 0; i < 2; ++i) {
    r->b.tdc_model[i].power_on();
    CHECK(!r->b.tdc_model[i].measuring);
    r->step();
    CHECK_EQ(r->fw.counters().converter_restarts, i + 1u);
    CHECK(r->b.tdc_model[i].measuring);
    CHECK(r->fw.up());
    // Both count their reference periods from the release of RSTIDX: it is released again.
    CHECK_EQ(r->b.rstidx_releases, i + 2u);
    const std::uint64_t edges = n.edges, unpaired = r->fw.counters().unpaired;
    const std::uint64_t used = n.pps_used, refused = n.refused;
    r->step();
    CHECK(n.edges - edges > 100); // the TCXO's 100, the PPS and the read-backs
    CHECK_EQ(r->fw.counters().unpaired, unpaired);
    // The new index 0 is another moment, and the time goes on: the next pulse is taken.
    CHECK_EQ(n.pps_used, used + 1);
    CHECK_EQ(n.refused, refused);
  }
  CHECK_EQ(r->b.tdc_model[0].early + r->b.tdc_model[1].early, 0u);
}

TEST_CASE("twin: a board that starts within a second tells the OCXO's pulse as it is") {
  const hat_params p = hardware();
  // A quarter of a second and seven tenths of one before the first.
  for (const std::int64_t before : {2'500'000, 7'000'000}) {
    auto r = std::make_unique<rig>(p, 40, unit_config(p), before);
    double told = 0;
    for (int s = 0; s < 60; ++s) {
      const second_report& rep = r->step();
      REQUIRE(rep.ocxo_pps);
      told = rep.ocxo_pps_offset - rep.local_phase;
    }
    // The pulse comes when the OCXO's own second is full, a channel's delay later. The delay
    // of the receiver's pulse is in the unit's calibration.
    const double truth =
        p.tdc[static_cast<std::size_t>(clocksim::hat_input::ocxo_pps)].offset / ref_hz -
        r->hat.last().truth.ocxo_phase;
    std::printf("OCXO pulse told %.1f ns, in truth %.1f ns\n", told * 1e9, truth * 1e9);
    CHECK(std::fabs(told - truth) < 4 * p.receiver.noise);
  }
}

TEST_CASE("twin: a converter that does not answer is counted, and goes on when it does") {
  auto r = power_on(39);
  for (int s = 0; s < 10; ++s)
    r->step();
  // Silent for want of edges first: it has its settings, and is left alone.
  r->hat.set_converter_fault(1, clocksim::converter_fault::empty);
  for (int s = 0; s < 5; ++s)
    r->step();
  CHECK_EQ(r->fw.counters().converter_absent + r->fw.counters().converter_restarts, 0u);
  r->b.tdc_model[0].absent = true;
  for (int s = 0; s < 5; ++s)
    r->step();
  CHECK_EQ(r->fw.counters().converter_absent, 5u);
  CHECK_EQ(r->fw.counters().converter_restarts, 0u);
  r->b.tdc_model[0].absent = false;
  r->hat.set_converter_fault(1, clocksim::converter_fault::none);
  const std::uint64_t used = r->fw.core().counters().pps_used;
  r->step();
  CHECK_EQ(r->fw.core().counters().pps_used, used + 1);
  CHECK_EQ(r->fw.counters().converter_absent, 5u);
  CHECK_EQ(r->b.rstidx_releases, 1u); // the other one kept its index 0 all the time
}

// The converter that started first measures while the other is not there: its results count
// from an index 0 of its own, and one of them waits when both get theirs.
TEST_CASE("twin: a result from before the common index 0 reaches no measurement") {
  const hat_params p = hardware();
  twin::board b;
  b.tdc_model[0].absent = true;
  firmware<twin::board> fw(b, unit_config(p));
  CHECK(!fw.start());
  CHECK(!fw.running());
  const input in = input_at(2, 1);
  REQUIRE(b.tdc_model[1].stop(0, 1000, 50'000));
  b.add_window(in, {15'000, 15});
  fw.service_converters(); // the run loop does so all the time
  REQUIRE(b.tdc_model[1].stop(0, 2000, 50'000));
  b.add_window(in, {30'000, 15});
  b.tdc_model[0].absent = false;
  b.delay.advance(1000);
  CHECK(fw.start());
  CHECK_EQ(b.rstidx_releases, 1u);
  b.add_window(in, {45'000, 15}); // the next edge's, whose result is still to come
  fw.service_converters();
  CHECK_EQ(fw.counters().unpaired, 2u);
  CHECK_EQ(fw.core().counters().edges + fw.core().counters().refused, 0u);
}

// The OCXO's frequency jumps by 1e-10: the loop removes it with a phase excursion below
// dy T (a type-2 loop of time constant T) and stays or returns to lock.
TEST_CASE("twin: an OCXO frequency step is pulled back within dy T") {
  auto r = power_on(36);
  REQUIRE(run_to_lock(*r) > 0);
  const gpsdo::discipline_config c = loop();
  std::vector<double> before;
  for (int s = 0; s < 1800; ++s) {
    r->step();
    before.push_back(r->error());
  }
  const double base = mean(before), noise = rms(before);
  const double dy = 1e-10;
  r->hat.ocxo_frequency_step(dy);
  double worst = 0;
  for (int s = 0; s < 3 * 3600; ++s) {
    r->step();
    worst = std::fmax(worst, std::fabs(r->error() - base));
  }
  std::printf("OCXO step %.0e: worst excursion %.1f ns (bound %.1f ns)\n", dy, worst * 1e9,
              (dy * c.tc_lock + 4 * noise) * 1e9);
  CHECK(worst < dy * c.tc_lock + 4 * noise);
  CHECK(r->fw.core().loop().current_mode() == gpsdo::mode::lock);
  CHECK(std::fabs(r->error() - base) < 4 * noise);
}

// A DAC write cut short on the bus: the driver forgets the code, the firmware rewrites it
// the next second, and the latch is never left holding a mixed word for more than that.
TEST_CASE("twin: a DAC write the bus cut short is rewritten the next second") {
  auto r = power_on(37);
  for (int s = 0; s < 120; ++s)
    r->step();
  // Every SPI transfer of one second cut after its first byte: the DACs latch half words.
  const std::uint64_t errors0 = r->fw.counters().dac_errors;
  r->b.spi_controller().inject({0, 1, serial_bus::bus_error::fault, 0});
  r->step();
  r->b.spi_controller().clear();
  const std::uint64_t errors = r->fw.counters().dac_errors - errors0;
  r->step();
  std::printf("bus fault: %llu DAC writes failed; latches %u / %u, actuator %lld / %lld\n",
              static_cast<unsigned long long>(errors), r->b.dac_model[0].latch,
              r->b.dac_model[1].latch,
              static_cast<long long>(r->fw.core().actuator().last().coarse),
              static_cast<long long>(r->fw.core().actuator().last().fine));
  CHECK(errors >= 1);
  CHECK_EQ(r->b.dac_model[0].latch,
           static_cast<std::uint16_t>(r->fw.core().actuator().last().coarse));
  CHECK_EQ(r->b.dac_model[1].latch,
           static_cast<std::uint16_t>(r->fw.core().actuator().last().fine));
}
