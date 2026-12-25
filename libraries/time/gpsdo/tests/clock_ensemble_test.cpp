// The N-clock ensemble (clock_ensemble.hpp) and its characterization (characterize.hpp),
// against clocksim's power-law oscillators with fixed seeds. Where a result has a closed
// form it is stated and tested against:
//   - a clock with white FM q measured with white PM r each epoch reaches the posterior
//     phase variance P(q, r) = (-q + sqrt(q^2 + 4 q r)) / 2 (the scalar Riccati equation);
//     two independent references of variance r act as one of r / 2;
//   - in holdover, clocks predicted with independent errors of variance V_i combine to
//     1 / sum(1 / V_i); with V_i proportional to q_i the ensemble's rms over the best
//     clock's is sqrt(1 / sum(q_best / q_i));
//   - a filter tuned for r_model but fed r_true has the steady-state error variance of a
//     fixed-gain scalar filter (mismatched() below), which is how double counting shows.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/characterize.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::gpsdo;

namespace {

clocksim::oscillator_params clock(double q1, double q2 = 0.0, double y0 = 0.0) {
  clocksim::oscillator_params p;
  p.y0 = y0;
  p.noise = {0.0, q1, q2, 0.0};
  return p;
}

// Posterior steady-state phase variance: random-walk phase (white FM q), white PM r.
double riccati(double q, double r) { return (-q + std::sqrt(q * q + 4 * q * r)) / 2; }

// The same filter tuned for r_model, measuring with r_true: its fixed steady gain K and
// the actual error variance P = (1 - K)^2 (P + q) + K^2 r_true.
double mismatched(double q, double r_model, double r_true) {
  const double prior = riccati(q, r_model) + q;
  const double k = prior / (prior + r_model);
  const double a = (1 - k) * (1 - k);
  return (a * q + k * k * r_true) / (1 - a);
}

phase_sample at(bool valid, std::int64_t k, double z) { return {valid, k, z}; }

member_config reference(double r, double bias_variance = 0.0) {
  member_config m;
  m.role = member_role::reference;
  m.variance = r;
  m.bias_variance = bias_variance;
  return m;
}
member_config oscillator(double q1, double r, double q2 = 0.0) {
  member_config m;
  m.role = member_role::oscillator;
  m.variance = r;
  m.noise = {0.0, q1, q2, 0.0};
  return m;
}

// The monitor's default CUSUM raises a false step every ~10^7 healthy epochs per source,
// and each re-opens a covariance; the statistical tests run 10^5 source-epochs and
// compare with closed forms, so they raise h a little past that.
monitor_config quiet_monitor() {
  monitor_config m;
  m.cusum_h = 16.0;
  return m;
}

} // namespace

TEST_CASE("clock ensemble: configurations that contradict themselves are refused") {
  using E = clock_ensemble<3, 1>;
  E::config c;
  c.members = {reference(1e-18), oscillator(1e-20, 1e-22), oscillator(1e-20, 1e-22)};
  c.groups[0] = {1e-18, 0.0};
  CHECK(E::valid(c));
  auto bad = c;
  bad.members[2].same_clock = 0; // a reference has no clock to share
  CHECK(!E::valid(bad));
  bad = c;
  bad.members[2].same_clock = 2; // itself
  CHECK(!E::valid(bad));
  bad = c;
  bad.members[2].same_clock = 1;
  bad.members[1].same_clock = 2; // a chain
  CHECK(!E::valid(bad));
  bad = c;
  bad.members[0].group = 1; // no such group
  CHECK(!E::valid(bad));
  bad = c;
  bad.members[1].variance = 0.0;
  CHECK(!E::valid(bad));
  bad = c;
  bad.groups[0].correlation = 1.0;
  CHECK(!E::valid(bad));
  bad = c;
  bad.members[2].role = member_role::derived;
  bad.members[2].group = 0;
  CHECK(!E::valid(bad));
  bad = c;
  bad.monitor.recover = max_recover + 1; // its members' monitors would refuse it
  CHECK(!E::valid(bad));
  bad = c;
  bad.members[2].same_clock = 1;
  CHECK(E::valid(bad));
}

// Two independent references of 3 ns white PM with a clock of white FM 1e-20: alone each
// gives P(q, r), together P(q, r / 2): 0.543 ns and 0.455 ns rms, a ratio of 0.838, both
// far below the 3 ns of either reference read raw.
TEST_CASE("clock ensemble: two independent references beat either alone by the theory") {
  constexpr double q = 1e-20, r = 9e-18;
  double rms[2] = {}, reported[2] = {};
  for (int both = 0; both < 2; ++both) {
    clock_ensemble_config<2> c;
    c.local = {0.0, q, 0.0, 0.0};
    c.monitor = quiet_monitor();
    c.members = {reference(r), reference(r)};
    clock_ensemble<2> ens(c);
    clocksim::oscillator local(clock(q, 0.0, 1e-9), 1);
    clocksim::normal_source noise(2);
    double sum = 0, rep = 0;
    int n = 0;
    for (std::int64_t k = 0; k < 33000; ++k) {
      local.step(1.0);
      const double z0 = local.phase() - std::sqrt(r) * noise.normal();
      const double z1 = local.phase() - std::sqrt(r) * noise.normal();
      ens.update({at(true, k, z0), at(both == 1, k, z1)});
      if (k >= 3000) {
        const auto t = ens.time();
        const double e = t.phase - local.phase();
        sum += e * e;
        rep += t.covariance(0, 0);
        ++n;
      }
    }
    rms[both] = std::sqrt(sum / n);
    reported[both] = std::sqrt(rep / n);
  }
  const double want1 = std::sqrt(riccati(q, r)), want2 = std::sqrt(riccati(q, r / 2));
  std::printf("two references: one %.4g s (theory %.4g, reported %.4g), both %.4g s (theory %.4g, "
              "reported %.4g), ratio %.3f (theory %.3f)\n",
              rms[0], want1, reported[0], rms[1], want2, reported[1], rms[1] / rms[0],
              want2 / want1);
  CHECK(std::fabs(rms[0] / want1 - 1) < 0.08);
  CHECK(std::fabs(rms[1] / want2 - 1) < 0.08);
  CHECK(std::fabs((rms[1] / rms[0]) / (want2 / want1) - 1) < 0.06);
  CHECK(std::fabs(reported[0] / want1 - 1) < 0.05);
  CHECK(std::fabs(reported[1] / want2 - 1) < 0.05);
  CHECK(rms[1] < 3e-9 / 5);
}

namespace {

enum class layout { local_only, three_clocks, box_declared, box_undeclared };

struct mc_result {
  double actual = 0.0;   // mean squared time error at the end of holdover, s^2
  double reported = 0.0; // the mean variance the filter reported for it
};

// Lock to a 0.1 ns reference for 200 s, then 200 s of holdover; the time error at the end.
// The filter's reported variance does not depend on the data (only on which samples were
// present), so it is the filter's own prediction of the benefit; the Monte Carlo checks
// that the actual errors agree with it.
// The local clock has white FM q. three_clocks: two more free-running clocks of q and 2q.
// box: one more clock of q, seen as a PPS (1 ns) and a 10 MHz (10 ps, 37 ns away),
// declared as one clock (same_clock) or not (two clocks).
mc_result holdover_monte_carlo(layout l, int runs) {
  constexpr double q = 1e-20, rg = 1e-20, rc = 1e-22, rp = 1e-18, b10 = 37e-9;
  clock_ensemble_config<3> c;
  c.local = {0.0, q, 0.0, 0.0};
  c.monitor = quiet_monitor();
  // The clocks have no drift, and the filter is told so: a drift learned from 300 s of a
  // noisy reference is an error common to every clock, which more clocks cannot reduce.
  c.local_drift_variance = 1e-40;
  c.members[0] = reference(rg);
  const bool box = l == layout::box_declared || l == layout::box_undeclared;
  if (box) {
    c.members[1] = oscillator(q, rp);
    c.members[2] = oscillator(q, rc);
    if (l == layout::box_declared) {
      c.members[2].same_clock = 1;
      c.members[2].bias_variance = 1e-12;
    }
  } else {
    c.members[1] = oscillator(q, rc);
    c.members[2] = oscillator(2 * q, rc);
  }
  c.members[1].drift_variance = c.members[2].drift_variance = 1e-40;
  mc_result out;
  for (int run = 0; run < runs; ++run) {
    const auto seed = static_cast<std::uint64_t>(1000 + 10 * run);
    clock_ensemble<3> ens(c);
    clocksim::oscillator local(clock(q, 0.0, 1e-9), seed), a(clock(q, 0.0, -2e-9), seed + 1),
        b(clock(2 * q, 0.0, 5e-10), seed + 2);
    clocksim::normal_source noise(seed + 3);
    const bool members = l != layout::local_only;
    for (std::int64_t k = 0; k < 400; ++k) {
      local.step(1.0);
      a.step(1.0);
      b.step(1.0);
      const double vg = std::sqrt(rg) * noise.normal(), v1 = noise.normal(), v2 = noise.normal();
      std::array<phase_sample, 3> z{};
      z[0] = at(k < 200, k, local.phase() - vg);
      if (box) {
        z[1] = at(true, k, local.phase() - a.phase() - std::sqrt(rp) * v1);
        z[2] = at(true, k, local.phase() - a.phase() - b10 - std::sqrt(rc) * v2);
      } else {
        z[1] = at(members, k, local.phase() - a.phase() - std::sqrt(rc) * v1);
        z[2] = at(members, k, local.phase() - b.phase() - std::sqrt(rc) * v2);
      }
      ens.update(z);
    }
    const auto t = ens.time();
    const double e = t.phase - local.phase();
    out.actual += e * e / runs;
    out.reported += t.covariance(0, 0) / runs;
  }
  return out;
}

// 250 runs: a variance is known to about 9%, an rms ratio to about 6% (1 sigma).
constexpr int holdover_runs = 250;

// The local clock alone, shared by the two holdover tests (the same seeds every call).
const mc_result& local_alone() {
  static const mc_result r = holdover_monte_carlo(layout::local_only, holdover_runs);
  return r;
}

} // namespace

// Three free-running clocks of white FM q, q and 2q after the reference is lost: the
// ensemble's time error has variance 1 / (1/V + 1/V + 1/2V) = 0.4 V, an rms of 0.632 of
// the local clock's alone.
// (The phase and frequency errors left from the lock are common to every clock and not
// reduced by more of them; with a 0.1 ns reference they are under 1% of the holdover
// variance.) The filter's own ratio is exact; the Monte Carlo's is known to about 6%.
TEST_CASE("clock ensemble: in holdover three clocks beat the best one by the theory") {
  const auto& alone = local_alone();
  const auto three = holdover_monte_carlo(layout::three_clocks, holdover_runs);
  const double ratio = std::sqrt(three.actual / alone.actual), want = std::sqrt(1 / 2.5);
  const double predicted = std::sqrt(three.reported / alone.reported);
  std::printf("holdover 200 s: local alone %.4g s rms (reported %.4g), three clocks %.4g s "
              "(reported %.4g); ratio %.3f, filter's %.3f, theory %.3f\n",
              std::sqrt(alone.actual), std::sqrt(alone.reported), std::sqrt(three.actual),
              std::sqrt(three.reported), ratio, predicted, want);
  CHECK(std::fabs(predicted / want - 1) < 0.05);
  CHECK(std::fabs(ratio / want - 1) < 0.18);
  CHECK(std::fabs(std::sqrt(three.actual / three.reported) - 1) < 0.15);
  CHECK(std::fabs(std::sqrt(alone.actual / alone.reported) - 1) < 0.15);
}

// One external box (clock of q) seen through its PPS and its 10 MHz. Declared as one clock
// the ensemble is the local clock and the box: 0.707 of the local alone, and the filter's
// reported variance is its actual one. Declared as two clocks it counts the box twice: it
// reports V / 3 while the error is (1/9 + 4/9) V = 5V / 9, an actual-to-reported variance
// ratio of 5/3.
TEST_CASE("clock ensemble: a PPS and a 10 MHz from one box are one clock, not two") {
  const auto& alone = local_alone();
  const auto one = holdover_monte_carlo(layout::box_declared, holdover_runs);
  const auto two = holdover_monte_carlo(layout::box_undeclared, holdover_runs);
  const double ratio = std::sqrt(one.actual / alone.actual);
  const double predicted = std::sqrt(one.reported / alone.reported);
  const double consistent = one.actual / one.reported, counted_twice = two.actual / two.reported;
  std::printf("one box: declared %.3f of the local alone (filter's %.3f, theory 0.707), "
              "actual/reported variance %.3f; undeclared actual/reported %.3f (theory 1.667)\n",
              ratio, predicted, consistent, counted_twice);
  CHECK(std::fabs(predicted / std::sqrt(0.5) - 1) < 0.05);
  CHECK(std::fabs(ratio / std::sqrt(0.5) - 1) < 0.18);
  CHECK(std::fabs(consistent - 1) < 0.3);
  CHECK(std::fabs(counted_twice / (5.0 / 3.0) - 1) < 0.2);
}

namespace {

struct group_result {
  double actual = 0.0, reported = 0.0;
};

// GNSS and a GNSS-disciplined box: each reads time with a private 1 ns error plus a
// common 3 ns error (white). Declared as a correlation group, or as two independent
// references of the same marginal variance (10e-18 each).
template <std::size_t G>
group_result correlated_references() {
  constexpr double q = 1e-20, sc = 3e-9, sp = 1e-9;
  clock_ensemble_config<2, G> c;
  c.local = {0.0, q, 0.0, 0.0};
  c.monitor = quiet_monitor();
  if constexpr (G == 1) {
    c.members = {reference(sp * sp), reference(sp * sp)};
    c.members[0].group = c.members[1].group = 0;
    c.groups[0] = {sc * sc, 0.0};
  } else {
    c.members = {reference(sc * sc + sp * sp), reference(sc * sc + sp * sp)};
  }
  clock_ensemble<2, G> ens(c);
  clocksim::oscillator local(clock(q, 0.0, 1e-9), 5);
  clocksim::normal_source noise(6);
  group_result out;
  int n = 0;
  for (std::int64_t k = 0; k < 33000; ++k) {
    local.step(1.0);
    const double common = sc * noise.normal();
    const double z0 = local.phase() - common - sp * noise.normal();
    const double z1 = local.phase() - common - sp * noise.normal();
    ens.update({at(true, k, z0), at(true, k, z1)});
    if (k >= 3000) {
      const auto t = ens.time();
      const double e = t.phase - local.phase();
      out.actual += e * e;
      out.reported += t.covariance(0, 0);
      ++n;
    }
  }
  out.actual /= n;
  out.reported /= n;
  return out;
}

} // namespace

// Declared, the pair is worth one reference of sc^2 + sp^2 / 2 and the filter says so.
// Undeclared, the filter believes (sc^2 + sp^2) / 2 and its fixed gain lets through more
// than it reports: actual over reported is mismatched(q, 5e-18, 9.5e-18) / P(q, 5e-18).
TEST_CASE("clock ensemble: references correlated through GNSS are not counted twice") {
  constexpr double q = 1e-20;
  const auto declared = correlated_references<1>();
  const auto undeclared = correlated_references<0>();
  const double best = riccati(q, 9.5e-18);
  const double over = mismatched(q, 5e-18, 9.5e-18) / riccati(q, 5e-18);
  std::printf("correlated references: declared %.4g s rms (theory %.4g), actual/reported %.3f; "
              "undeclared actual/reported %.3f (theory %.3f)\n",
              std::sqrt(declared.actual), std::sqrt(best), declared.actual / declared.reported,
              undeclared.actual / undeclared.reported, over);
  CHECK(std::fabs(std::sqrt(declared.actual / best) - 1) < 0.08);
  CHECK(std::fabs(declared.actual / declared.reported - 1) < 0.12);
  CHECK(std::fabs((undeclared.actual / undeclared.reported) / over - 1) < 0.12);
  CHECK(over > 1.4);
}

// The Raspberry Pi's clock (white FM 1e-14: 1e-7 at 1 s) beside an OCXO, a TCXO and GNSS:
// its gain on the ensemble time is negligible and the ensemble is the same with or
// without it, by its weight and not by quarantine: it is used every epoch.
TEST_CASE("clock ensemble: a very noisy member gets almost no weight") {
  double rms[2] = {}, gain_gnss = 0, gain_tcxo = 0, gain_pi = 0;
  int pi_used = 0;
  for (int with_pi = 0; with_pi < 2; ++with_pi) {
    clock_ensemble_config<3> c;
    c.local = {0.0, 1e-24, 1e-30, 0.0};
    c.monitor = quiet_monitor();
    c.members = {reference(9e-18), oscillator(1e-20, 1e-22, 1e-26),
                 oscillator(1e-14, 1e-22, 1e-18)};
    clock_ensemble<3> ens(c);
    clocksim::oscillator ocxo(clock(1e-24, 1e-30, 3e-9), 7), tcxo(clock(1e-20, 1e-26, 2e-7), 8),
        pi(clock(1e-14, 1e-18, 3e-6), 9);
    clocksim::normal_source noise(10);
    double sum = 0;
    int n = 0;
    for (std::int64_t k = 0; k < 6000; ++k) {
      ocxo.step(1.0);
      tcxo.step(1.0);
      pi.step(1.0);
      const double vg = 3e-9 * noise.normal(), vt = 1e-11 * noise.normal(),
                   vp = 1e-11 * noise.normal();
      ens.update({at(true, k, ocxo.phase() - vg), at(true, k, ocxo.phase() - tcxo.phase() - vt),
                  at(with_pi == 1, k, ocxo.phase() - pi.phase() - vp)});
      if (k >= 1000) {
        const double e = ens.time().phase - ocxo.phase();
        sum += e * e;
        ++n;
        if (with_pi == 1) {
          gain_gnss += std::fabs(ens.status(0).gain);
          gain_tcxo += std::fabs(ens.status(1).gain);
          gain_pi += std::fabs(ens.status(2).gain);
          pi_used += ens.status(2).used ? 1 : 0;
        }
      }
    }
    rms[with_pi] = std::sqrt(sum / n);
  }
  std::printf("noisy member: rms without %.4g s, with %.4g s; mean gains GNSS %.3g, TCXO %.3g, "
              "Pi %.3g; Pi used %d of 5000\n",
              rms[0], rms[1], gain_gnss / 5000, gain_tcxo / 5000, gain_pi / 5000, pi_used);
  CHECK(std::fabs(rms[1] / rms[0] - 1) < 0.01);
  CHECK(pi_used >= 4990);
  CHECK(gain_pi < 1e-2 * gain_gnss);
  CHECK(gain_pi < 1e-2 * gain_tcxo);
}

// Members come and go: a TCXO gap of 10 s resumes where it was; a gap of 1000 s (past
// reinit_after) ends with the TCXO re-plugged 1 us away, which restarts it instead of
// faulting it; GNSS returns after a 600 s outage without a fault.
TEST_CASE("clock ensemble: members drop out and return without faults") {
  clock_ensemble_config<2> c;
  c.local = {0.0, 1e-24, 1e-30, 0.0};
  c.members = {reference(9e-18), oscillator(1e-20, 1e-22)};
  c.reinit_after = 600;
  c.monitor = quiet_monitor();
  clock_ensemble<2> ens(c);
  clocksim::oscillator ocxo(clock(1e-24, 1e-30, 3e-9), 11), tcxo(clock(1e-20, 0.0, 2e-7), 12);
  clocksim::normal_source noise(13);
  int faults = 0, tcxo_used = 0, gnss_used_back = 0;
  double worst = 0, replug = 0;
  bool used_after_short = false, used_after_long = false;
  for (std::int64_t k = 0; k < 7000; ++k) {
    ocxo.step(1.0);
    tcxo.step(1.0);
    if (k == 4000)
      replug = 1e-6;
    const bool t_in = !(k >= 2000 && k < 2010) && !(k >= 3000 && k < 4000);
    const bool g_in = !(k >= 5000 && k < 5600);
    const double vg = 3e-9 * noise.normal(), vt = 1e-11 * noise.normal();
    const auto out = ens.update(
        {at(g_in, k, ocxo.phase() - vg), at(t_in, k, ocxo.phase() - tcxo.phase() - replug - vt)});
    if (k >= 1000) {
      faults += out.fault.kind != blame::none ? 1 : 0;
      const double e = std::fabs(ens.time().phase - ocxo.phase());
      worst = e > worst ? e : worst;
    }
    used_after_short = k == 2010 ? ens.status(1).used : used_after_short;
    used_after_long = k == 4000 ? ens.status(1).used : used_after_long;
    tcxo_used += k >= 4000 && k < 4300 && ens.status(1).used ? 1 : 0;
    gnss_used_back += k >= 5600 && k < 5900 && ens.status(0).used ? 1 : 0;
  }
  const double tcxo_err = std::fabs(ens.member(1).phase - (tcxo.phase() + replug));
  std::printf("dropouts: %d faults, worst time error %.3g s, TCXO used %d of 300 after its "
              "return (phase error %.3g s), GNSS %d of 300\n",
              faults, worst, tcxo_used, tcxo_err, gnss_used_back);
  CHECK(faults < 4); // the gate's false-alarm rate (1e-4 per sample) allows a stray outlier
  CHECK(used_after_short);
  CHECK(used_after_long);
  CHECK(tcxo_used > 295);
  CHECK(gnss_used_back > 295);
  CHECK(tcxo_err < 1e-9);
  CHECK(worst < 10e-9);
}

namespace {

enum class culprit { gnss, external, tcxo, box, local };

struct fault_run {
  attribution first; // the first attribution at or after the fault
  std::int64_t when = -1;
  // Epochs the TCXO spent quarantined (a step blamed on it; an isolated outlier, which the
  // 1e-4 gate allows by chance, is not a step).
  int tcxo_blamed = 0;
  double time_error = 0.0; // at the end
  double gnss_offset = 0.0;
  int quarantines = 0;     // entries into quarantine after the fault, every member
  bool all_healthy = true; // at the end, every member healthy and used
};

// GNSS and an external reference (an independent source with a 120 ns cable delay to be
// learned), a TCXO, and a box seen through its PPS and its 10 MHz (same clock). At 2000 s
// one of them, or the local oscillator, steps by 200 ns; 1200 s follow.
constexpr std::int64_t step_at = 2000;

fault_run step_in(culprit who, bool external_present = true) {
  clock_ensemble_config<5> c;
  c.local = {0.0, 1e-24, 1e-30, 0.0};
  c.members = {reference(9e-18), reference(9e-18, 1e-14), oscillator(1e-20, 1e-22),
               oscillator(1e-22, 1e-18), oscillator(1e-22, 1e-22)};
  c.members[4].same_clock = 3;
  c.members[4].bias_variance = 1e-12;
  c.monitor = quiet_monitor(); // no false quarantine in progress when the step comes
  clock_ensemble<5> ens(c);
  clocksim::oscillator ocxo(clock(1e-24, 1e-30, 3e-9), 21), tcxo(clock(1e-20, 0.0, 2e-7), 22),
      box(clock(1e-22, 0.0, -4e-11), 23);
  clocksim::normal_source noise(24);
  fault_run r;
  std::array<source_state, 5> was{};
  for (std::int64_t k = 0; k < step_at + 1200; ++k) {
    ocxo.step(1.0);
    tcxo.step(1.0);
    box.step(1.0);
    const double s = k >= step_at ? 200e-9 : 0.0;
    const double xl = ocxo.phase() + (who == culprit::local ? s : 0.0);
    const double eg = 3e-9 * noise.normal() + (who == culprit::gnss ? s : 0.0);
    const double ee = 120e-9 + 3e-9 * noise.normal() + (who == culprit::external ? s : 0.0);
    const double et = tcxo.phase() + 1e-11 * noise.normal() + (who == culprit::tcxo ? s : 0.0);
    const double xb = box.phase() + (who == culprit::box ? s : 0.0);
    const double ep = xb + 1e-9 * noise.normal(), e10 = xb + 37e-9 + 1e-11 * noise.normal();
    const auto out =
        ens.update({at(true, k, xl - eg), at(external_present, k, xl - ee), at(true, k, xl - et),
                    at(true, k, xl - ep), at(true, k, xl - e10)});
    if (k >= step_at && r.when < 0 && out.fault.kind != blame::none) {
      r.first = out.fault;
      r.when = k;
    }
    r.tcxo_blamed += ens.status(2).kind == fault::step ? 1 : 0;
    for (std::size_t i = 0; i < 5; ++i) {
      const source_state now = ens.status(i).state;
      r.quarantines +=
          k >= step_at && now == source_state::quarantined && was[i] == source_state::healthy ? 1
                                                                                              : 0;
      was[i] = now;
    }
  }
  for (std::size_t i = 0; i < 5; ++i)
    r.all_healthy = r.all_healthy && (!external_present && i == 1 ? true : ens.status(i).used);
  r.time_error = ens.time().phase - ocxo.phase();
  r.gnss_offset = ens.member(0).offset;
  return r;
}

} // namespace

TEST_CASE("clock ensemble: a phase that is not finite is an absent sample") {
  clock_ensemble_config<2> c;
  c.local = {0.0, 1e-24, 1e-30, 0.0};
  c.members = {reference(9e-18), oscillator(1e-20, 1e-22)};
  clock_ensemble<2> told(c), absent(c);
  auto seen = std::make_unique<characterizer<2, 2>>(),
       missed = std::make_unique<characterizer<2, 2>>();
  clocksim::normal_source noise(13);
  for (std::int64_t k = 0; k < 200; ++k) {
    const phase_sample a = at(true, k, 3e-9 * noise.normal());
    const phase_sample b = at(true, k, 1e-11 * noise.normal());
    const phase_sample bad = at(true, k, k % 2 == 0 ? std::nan("") : HUGE_VAL);
    const std::array<phase_sample, 2> with{k % 7 == 3 ? bad : a, k % 11 == 0 ? bad : b};
    const std::array<phase_sample, 2> without{k % 7 == 3 ? at(false, k, 0) : a,
                                              k % 11 == 0 ? at(false, k, 0) : b};
    told.update(with);
    absent.update(without);
    seen->add(with);
    missed->add(without);
    CHECK_EQ(told.status(0).present, k % 7 != 3);
  }
  CHECK_EQ(told.time().phase, absent.time().phase);
  CHECK_EQ(told.time().covariance(0, 0), absent.time().covariance(0, 0));
  CHECK(std::isfinite(told.time().phase));
  const auto x = seen->pair_avar(0, 1, 0), y = missed->pair_avar(0, 1, 0);
  CHECK_EQ(x, y);
}

TEST_CASE("clock ensemble: a step is attributed to the member, the shared source or the local "
          "oscillator") {
  const auto g = step_in(culprit::gnss), e = step_in(culprit::external), t = step_in(culprit::tcxo),
             b = step_in(culprit::box), l = step_in(culprit::local);
  std::printf("attribution: gnss %d/%d at %lld, external %d/%d, tcxo %d/%d, box %d/%d src %d, "
              "local %d\n",
              static_cast<int>(g.first.kind), g.first.member, static_cast<long long>(g.when),
              static_cast<int>(e.first.kind), e.first.member, static_cast<int>(t.first.kind),
              t.first.member, static_cast<int>(b.first.kind), b.first.member, b.first.source,
              static_cast<int>(l.first.kind));
  CHECK(g.first.kind == blame::member);
  CHECK(g.first.member == 0);
  CHECK(e.first.kind == blame::member);
  CHECK(e.first.member == 1);
  CHECK(t.first.kind == blame::member);
  CHECK(t.first.member == 2);
  CHECK(b.first.kind == blame::source);
  CHECK(b.first.source == 3);
  CHECK(l.first.kind == blame::local);
  for (const auto& r : {g, e, t, b, l}) {
    CHECK(r.when == step_at);
    CHECK(r.all_healthy); // every member re-aligned and in use 1200 s later
  }
  CHECK(g.tcxo_blamed == 0);
  // Each member that saw the step is quarantined once: the box's PPS and 10 MHz (2), every
  // member for the local oscillator (5). A member re-aligned on residuals watched against
  // a prediction that has since moved would fault and be quarantined again.
  std::printf("quarantines: gnss %d, external %d, tcxo %d, box %d, local %d\n", g.quarantines,
              e.quarantines, t.quarantines, b.quarantines, l.quarantines);
  CHECK(g.quarantines == 1);
  CHECK(e.quarantines == 1);
  CHECK(t.quarantines == 1);
  CHECK(b.quarantines == 2);
  CHECK(l.quarantines == 5);
}

// With another healthy reference, a GNSS step is GNSS's own: its offset absorbs it and
// time does not move. As the only reference it moves time (and every clock) with it, as
// the three-clock ensemble does.
TEST_CASE("clock ensemble: a step in one of two references moves its offset, not time") {
  const auto two = step_in(culprit::gnss, true);
  const auto one = step_in(culprit::gnss, false);
  std::printf("GNSS step: with the external reference time error %.3g s, GNSS offset %.3g s; "
              "alone time error %.3g s\n",
              two.time_error, two.gnss_offset, one.time_error);
  CHECK(std::fabs(two.time_error) < 10e-9);
  CHECK(std::fabs(two.gnss_offset - 200e-9) < 10e-9);
  // GNSS's edges came 200 ns late: following it puts the local clock 200 ns behind.
  CHECK(std::fabs(one.time_error + 200e-9) < 20e-9);
  CHECK(one.tcxo_blamed == 0);
}

// A slow common error (Gauss-Markov, 100 s correlation time, 2 ns) under GNSS and a box
// disciplined to it, 1 ns private noise each. No filter can average it away: declared,
// the ensemble reports it and its error matches what it reports; undeclared, it believes
// two white references and claims a fraction of its real error.
TEST_CASE("clock ensemble: a slow common error of a group is reported, not averaged away") {
  constexpr double q = 1e-20, sc = 2e-9, sp = 1e-9;
  const double phi = std::exp(-1.0 / 100);
  double ratio[2] = {}, rms[2] = {};
  for (int declared = 0; declared < 2; ++declared) {
    clock_ensemble_config<2, 1> c;
    c.local = {0.0, q, 0.0, 0.0};
    c.monitor = quiet_monitor();
    c.members = {reference(sp * sp), reference(sp * sp)};
    if (declared == 1) {
      c.members[0].group = c.members[1].group = 0;
    } else {
      c.members[0].variance = c.members[1].variance = sc * sc + sp * sp;
    }
    c.groups[0] = {sc * sc, phi};
    clock_ensemble<2, 1> ens(c);
    clocksim::oscillator local(clock(q, 0.0, 1e-9), 61);
    clocksim::normal_source noise(62);
    double common = sc * noise.normal(), actual = 0, reported = 0;
    int n = 0;
    for (std::int64_t k = 0; k < 20000; ++k) {
      local.step(1.0);
      common = phi * common + sc * std::sqrt(1 - phi * phi) * noise.normal();
      const double z0 = local.phase() - common - sp * noise.normal();
      const double z1 = local.phase() - common - sp * noise.normal();
      ens.update({at(true, k, z0), at(true, k, z1)});
      if (k >= 2000) {
        const auto t = ens.time();
        const double e = t.phase - local.phase();
        actual += e * e;
        reported += t.covariance(0, 0);
        ++n;
      }
    }
    ratio[declared] = actual / reported;
    rms[declared] = std::sqrt(actual / n);
  }
  std::printf("slow common error: declared %.3g s rms, actual/reported %.3f; undeclared %.3g s "
              "rms, actual/reported %.3f\n",
              rms[1], ratio[1], rms[0], ratio[0]);
  CHECK(std::fabs(ratio[1] - 1) < 0.25);
  CHECK(ratio[0] > 5);
}

// The local oscillator steered by a +-1e-9 square wave (200 s each sign) and told so with
// applied_local(): the steps are predicted, not read as faults, and the time error stays
// at its unsteered level.
TEST_CASE("clock ensemble: known steering of the local oscillator is predicted") {
  clock_ensemble_config<2> c;
  c.local = {0.0, 1e-24, 1e-30, 0.0};
  c.members = {reference(9e-18), oscillator(1e-20, 1e-22)};
  c.monitor = quiet_monitor();
  clock_ensemble<2> ens(c);
  clocksim::oscillator ocxo(clock(1e-24, 1e-30, 3e-9), 71), tcxo(clock(1e-20, 0.0, 2e-7), 72);
  clocksim::normal_source noise(73);
  double steered_y = 0, steered_x = 0, worst = 0;
  int faults = 0;
  for (std::int64_t k = 0; k < 4000; ++k) {
    ocxo.step(1.0);
    tcxo.step(1.0);
    steered_x += steered_y; // the steering held over the last second
    const double xl = ocxo.phase() + steered_x;
    const auto out = ens.update({at(true, k, xl - 3e-9 * noise.normal()),
                                 at(true, k, xl - tcxo.phase() - 1e-11 * noise.normal())});
    if (k >= 500) {
      faults += out.fault.kind != blame::none ? 1 : 0;
      const double e = std::fabs(ens.time().phase - xl);
      worst = e > worst ? e : worst;
    }
    const double want = (k / 200) % 2 == 0 ? 1e-9 : -1e-9;
    if (k >= 500 && want != steered_y) {
      ens.applied_local(want - steered_y);
      steered_y = want;
    }
  }
  std::printf("steering: %d faults, worst time error %.3g s\n", faults, worst);
  CHECK(faults < 3);
  CHECK(worst < 5e-9);
}

// The ensemble PPS read back (derived): compared with the trim commanded, a fault in its
// chain is attributed to it, and it never changes the estimate.
TEST_CASE("clock ensemble: a derived output is monitored and never estimates") {
  double phase[2] = {};
  attribution seen;
  for (int broken = 0; broken < 2; ++broken) {
    clock_ensemble_config<2> c;
    c.local = {0.0, 1e-24, 1e-30, 0.0};
    c.members = {reference(9e-18), member_config{}};
    c.members[1].role = member_role::derived;
    c.members[1].variance = 1e-20;
    clock_ensemble<2> ens(c);
    clocksim::oscillator ocxo(clock(1e-24, 1e-30, 3e-9), 31);
    clocksim::normal_source noise(32);
    for (std::int64_t k = 0; k < 2500; ++k) {
      ocxo.step(1.0);
      const double vg = 3e-9 * noise.normal(), vr = 1e-10 * noise.normal();
      const double trim = -ens.time().phase; // the output placed at ensemble time
      ens.expect(1, trim);
      const double readback = trim + vr + (broken == 1 && k >= 2000 ? 5e-9 : 0.0);
      const auto out = ens.update({at(true, k, ocxo.phase() - vg), at(true, k, readback)});
      if (broken == 1 && k == 2000)
        seen = out.fault;
    }
    phase[broken] = ens.time().phase;
  }
  CHECK(seen.kind == blame::member);
  CHECK(seen.member == 1);
  CHECK(phase[0] == phase[1]);
}

// The ensemble's records separate into each clock's own stability: four clocks of
// comparable levels (the local white FM 1e-20, an external oscillator 2e-20, a TCXO
// 4e-20 with random-walk FM 1e-24, GNSS white PM 1 ns), fitted from their own AVARs by the
// N-cornered hat, and a Pi clock (1e-16) characterized against the three oscillators.
TEST_CASE("clock ensemble: characterization recovers each clock's noise from pair records") {
  constexpr std::size_t K = 10;
  auto ch = std::make_unique<characterizer<4, K>>();
  clocksim::oscillator local(clock(1e-20, 0.0, 1e-9), 41), ext(clock(2e-20, 0.0, -3e-9), 42),
      tcxo(clock(4e-20, 1e-24, 2e-7), 43), pi(clock(1e-16, 0.0, 5e-6), 44);
  clocksim::normal_source noise(45);
  for (std::int64_t k = 0; k < (1 << 15); ++k) {
    local.step(1.0);
    ext.step(1.0);
    tcxo.step(1.0);
    pi.step(1.0);
    const double xl = local.phase();
    ch->add({at(true, k, xl - 1e-9 * noise.normal()), at(true, k, xl - ext.phase()),
             at(true, k, xl - tcxo.phase()), at(true, k, xl - pi.phase())});
  }
  // Clocks: 0 local, 1 GNSS, 2 external, 3 TCXO, 4 Pi.
  const characterizer<4, K>::mask four{true, true, true, true, false};
  const auto fl = ch->fit(0, four), fg = ch->fit(1, four), fe = ch->fit(2, four),
             ft = ch->fit(3, four);
  std::printf("fits: local q1 %.3g; GNSS r %.3g; external q1 %.3g; TCXO q1 %.3g q2 %.3g\n",
              fl.noise.q1, fg.noise.r, fe.noise.q1, ft.noise.q1, ft.noise.q2);
  REQUIRE(fl.ok && fg.ok && fe.ok && ft.ok);
  CHECK(std::fabs(fl.noise.q1 / 1e-20 - 1) < 0.25);
  CHECK(std::fabs(fg.noise.r / 1e-18 - 1) < 0.25);
  CHECK(std::fabs(fe.noise.q1 / 2e-20 - 1) < 0.25);
  CHECK(std::fabs(ft.noise.q1 / 4e-20 - 1) < 0.25);
  CHECK(ft.noise.q2 > 1e-24 / 3);
  CHECK(ft.noise.q2 < 1e-24 * 3);
  // At 1 s the individual AVARs follow the model within the estimates' noise.
  const auto v1 = ch->individual_avar(0, four);
  std::printf("AVAR at 1 s: local %.3g (model 1e-20), GNSS %.3g (model 3e-18)\n", v1[0], v1[1]);
  // The local clock is the quietest: its hat value carries the others' cross terms
  // (about sqrt(2 A_i A_j / edf) each), here some 20% of it.
  CHECK(std::fabs(v1[0] / 1e-20 - 1) < 0.35);
  CHECK(std::fabs(v1[1] / 3e-18 - 1) < 0.1);
  // The Pi clock against the three oscillators: its level, and its weight at 1 s.
  const characterizer<4, K>::mask with_pi{true, false, true, true, true};
  const auto fp = ch->fit(4, with_pi);
  const auto w = ch->weights(0, with_pi);
  std::printf("Pi: q1 %.3g, weight at 1 s %.3g (local %.3g)\n", fp.noise.q1, w[4], w[0]);
  REQUIRE(fp.ok);
  CHECK(std::fabs(fp.noise.q1 / 1e-16 - 1) < 0.25);
  CHECK(w[4] < 1e-3);
  CHECK(w[0] + w[2] + w[3] > 0.999);
  // Written into an ensemble configuration: the local clock and the members' levels.
  clock_ensemble_config<4> c;
  c.members = {reference(1.0), oscillator(1.0, 1.0), oscillator(1.0, 1.0), oscillator(1.0, 1.0)};
  CHECK(ch->configure(c, four) == 4);
  CHECK(c.local.q1 == fl.noise.q1);
  CHECK(c.members[0].variance == fg.noise.r);
  CHECK(c.members[2].noise.q2 == ft.noise.q2);
  CHECK(c.members[3].noise.q1 == 1.0); // the Pi was not characterized: left alone
}

TEST_CASE("clock ensemble: characterization skips gaps and removes the local steering") {
  // One member absent for 100 epochs: its terms at m = 1 are those of its two runs.
  auto ch = std::make_unique<characterizer<2, 3>>();
  auto steered = std::make_unique<characterizer<2, 3>>();
  clocksim::oscillator local(clock(1e-20, 0.0, 1e-9), 51), other(clock(1e-20), 52);
  double steer_y = 0, steer_x = 0;
  for (std::int64_t k = 0; k < 2048; ++k) {
    local.step(1.0);
    other.step(1.0);
    steer_x += steer_y; // the steering held over the last second
    const double z = local.phase() - other.phase();
    const bool in = k < 1000 || k >= 1100;
    ch->add({at(in, k, z), at(true, k, local.phase())});
    steered->add({at(in, k, z + steer_x), at(true, k, local.phase() + steer_x)});
    const double change = 1e-10 * std::sin(0.01 * static_cast<double>(k));
    steer_y += change;
    steered->applied_local(change);
  }
  CHECK(ch->pair_terms(0, 1, 0) == 998 + 946);
  CHECK(ch->pair_terms(1, 2, 0) == 998 + 946);
  CHECK(ch->pair_terms(0, 2, 0) == 2046);
  for (std::size_t k = 0; k < 3; ++k) {
    const double a = ch->pair_avar(0, 1, k), b = steered->pair_avar(0, 1, k);
    CHECK(std::fabs(b / a - 1) < 1e-3);
  }
}

// Two of the same, one of which is told that its zero moved: they differ by that and by
// nothing else, so nothing was taken for a fault.
TEST_CASE("clock ensemble: a zero that moved moves the time and blames no member") {
  constexpr double r = 9e-18, moved = 2e-6;
  clock_ensemble_config<2> c;
  c.local = {0.0, 1e-22, 0.0, 0.0};
  c.members = {reference(r), oscillator(1e-22, 1e-22)};
  clock_ensemble<2> still(c), told(c);
  discipline_config d;
  d.ocxo = c.local;
  d.measurement_variance = r;
  discipline loop_still(d), loop_told(d);
  clocksim::oscillator local(clock(1e-22), 61), other(clock(1e-22), 62);
  clocksim::normal_source noise(63);
  for (std::int64_t k = 0; k < 2000; ++k) {
    local.step(1.0);
    other.step(1.0);
    const double z = local.phase() + std::sqrt(r) * noise.normal();
    const auto second = at(true, k, local.phase() - other.phase());
    const double by = k < 1000 ? 0.0 : moved;
    if (k == 1000) {
      told.zero_moved(moved);
      loop_told.zero_moved(moved);
    }
    still.update({at(true, k, z), second});
    told.update({at(true, k, z + by), second});
    CHECK(std::fabs(told.time().phase - still.time().phase - by) < 1e-14);
    CHECK(std::fabs(told.member(1).phase - still.member(1).phase - by) < 1e-14);
    CHECK(told.status(0).kind == still.status(0).kind);
    CHECK(told.status(1).kind == still.status(1).kind);
    if (k <= 1000) { // from here on the loop steers what moved away
      const auto a = loop_still.update(at(true, k, z)), b = loop_told.update(at(true, k, z + by));
      CHECK(std::fabs(b.phase - a.phase - by) < 1e-14);
      CHECK_EQ(a.used, b.used);
      loop_still.applied(a.request);
      loop_told.applied(b.request);
    }
  }
}
