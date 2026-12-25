// The OCXO-TCXO ensemble: a joint filter of both oscillators against GNSS, and fault
// attribution among the three (design/hardware/gpsdo.md: the TCXO is the second
// oscillator for warm-up, integrity and the three-cornered hat).
//
// State (6, UD Kalman): [x_o, y_o, d_o, x_t, y_t, d_t], each oscillator's phase,
// frequency and drift against GNSS time. Measurements each second:
//   z_g = x_o + v_g          the GNSS PPS on the OCXO counter (receiver noise)
//   z_c = x_t - x_o + v_c    the OCXO's PPS on the TCXO counter (capture noise only)
// The two are independent (diagonal R), so they are applied as successive scalar
// updates, each judged by its own source monitor.
//
// A fault shows in the pattern of the two monitors: only z_g disturbed - GNSS (multipath,
// a receiver reset); only z_c disturbed - the TCXO; both disturbed at once - the OCXO
// (common to both). The verdict tells the disciplining loop whether to trust GNSS (enter
// holdover on the OCXO), or to distrust the OCXO (hold on GNSS alone, raise an alarm).
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>

#include <vtr/estimation/clock_model.hpp>
#include <vtr/estimation/kalman.hpp>
#include <vtr/gpsdo/monitor.hpp>
#include <vtr/gpsdo/pps.hpp>

namespace vtr::gpsdo {

enum class suspect : std::uint8_t { none, gnss, ocxo, tcxo };

struct ensemble_config {
  double tau = 1.0;
  estimation::clock_noise ocxo{};
  estimation::clock_noise tcxo{};
  double gnss_variance = 0.0;    // z_g measurement variance, s^2
  double capture_variance = 0.0; // z_c measurement variance, s^2
  monitor_config monitor{};
};

struct ensemble_output {
  suspect fault = suspect::none;
  bool used_gnss = false;
  bool used_cross = false;
};

class ensemble {
public:
  explicit ensemble(const ensemble_config& c) noexcept
      : c_(c), gnss_mon_(c.monitor), cross_mon_(c.monitor) {
    kf_.init(linalg::vector<6>{},
             linalg::matrix<6, 6>::diagonal({1e-6, 1e-12, 1e-20, 1e-6, 1e-10, 1e-18}));
  }

  // One second: zg (GNSS - OCXO phase) and zc (TCXO - OCXO phase), either may be absent.
  ensemble_output update(const phase_sample& zg, const phase_sample& zc) noexcept {
    predict();
    ensemble_output out;
    fault fg = fault::none, fc = fault::none;
    if (zg.usable()) {
      const linalg::vector<6> h{{1, 0, 0, 0, 0, 0}};
      init_once(0, zg.phase);
      const auto inn = kf_.preview(h, zg.phase, c_.gnss_variance);
      const verdict v = gnss_mon_.assess(inn);
      fg = v.kind;
      if (v.reacquire) {
        // GNSS settled at a new offset: both clocks are measured against it, so both
        // re-align (shifting the OCXO alone made the cross measurement look like a TCXO
        // step, review NM-12), with the rate, and their uncertainty re-opens, as in
        // discipline.
        const double dy = v.rate / c_.tau;
        reacquire(linalg::vector<6>{{v.offset, dy, 0, v.offset, dy, 0}}, {0, 1, 3, 4});
        gnss_mon_.accept();
      } else if (v.use) {
        kf_.update(h, zg.phase, c_.gnss_variance);
        out.used_gnss = true;
      }
    }
    if (zc.usable()) {
      const linalg::vector<6> h{{-1, 0, 0, 1, 0, 0}};
      init_once(1, zc.phase + kf_.state()[0]);
      const auto inn = kf_.preview(h, zc.phase, c_.capture_variance);
      const verdict v = cross_mon_.assess(inn);
      fc = v.kind;
      if (v.reacquire) {
        reacquire(linalg::vector<6>{{0, 0, 0, v.offset, v.rate / c_.tau, 0}}, {3, 4});
        cross_mon_.accept();
      } else if (v.use) {
        kf_.update(h, zc.phase, c_.capture_variance);
        out.used_cross = true;
      }
    }
    const bool g_bad = fg == fault::step || fg == fault::outlier;
    const bool c_bad = fc == fault::step || fc == fault::outlier;
    out.fault = g_bad && c_bad ? suspect::ocxo
                               : (g_bad ? suspect::gnss : (c_bad ? suspect::tcxo : suspect::none));
    return out;
  }

  [[nodiscard]] const estimation::ud_kalman<6>& filter() const noexcept { return kf_; }
  // Known steering of the OCXO (the TCXO free-runs).
  void applied_ocxo(double change) noexcept {
    kf_.shift(linalg::vector<6>{{0, change, 0, 0, 0, 0}});
  }

private:
  void predict() noexcept {
    const auto f3 = estimation::clock_transition(c_.tau);
    const auto qo = estimation::clock_process_noise(c_.ocxo, c_.tau);
    const auto qt = estimation::clock_process_noise(c_.tcxo, c_.tau);
    linalg::matrix<6, 6> f, q;
    for (std::size_t i = 0; i < 3; ++i)
      for (std::size_t j = 0; j < 3; ++j) {
        f(i, j) = f(i + 3, j + 3) = f3(i, j);
        q(i, j) = qo(i, j);
        q(i + 3, j + 3) = qt(i, j);
      }
    kf_.predict(f, q);
  }
  // Re-aligns the state by delta and re-opens the uncertainty of the phase and frequency
  // states named (adding to the diagonal keeps the covariance positive definite): the
  // phase by four measurement variances, the frequency by 1e-18 (1e-9 rms), as
  // discipline does on a reacquire.
  void reacquire(const linalg::vector<6>& delta,
                 std::initializer_list<std::size_t> states) noexcept {
    auto p = kf_.covariance();
    for (const std::size_t i : states)
      p(i, i) += i % 3 == 0 ? 4 * c_.gnss_variance : 1e-18;
    kf_.init(kf_.state() + delta, p);
  }
  void init_once(int which, double phase) noexcept {
    if (started_[which])
      return;
    started_[which] = true;
    auto x = kf_.state();
    x[which == 0 ? 0 : 3] = phase;
    kf_.set_state(x);
  }

  ensemble_config c_;
  estimation::ud_kalman<6> kf_;
  source_monitor gnss_mon_, cross_mon_;
  bool started_[2]{};
};

} // namespace vtr::gpsdo
