// Actuators: turning a requested fractional frequency correction into what the hardware
// takes (a DAC code for an oscillator's EFC, an addend for a PTP hardware clock's
// fine-correction NCO), with the quantization handled so it costs no long-term error.
//
//   sigma_delta<Order>  an exact integer noise-shaping quantizer: the request is a
//                       fixed-point value (F fraction bits), the output an integer code
//                       whose running average equals the request to within one code
//                       over the averaging time (order 1), with the quantization noise
//                       pushed to high frequencies (order 2: twice as steep), where the
//                       oscillator's own filtering and the loop remove it. Saturation is
//                       clamped without winding up the error state.
//   efc_model           fractional frequency versus DAC code, y = c0 + c1 u + c2 u^2
//                       (u the code normalized to [-1, 1]), learned online by
//                       recursive least squares from (code, measured frequency) pairs:
//                       the tuning gain is never assumed, only estimated (pull range and
//                       slope vary unit to unit and with age). inverse() gives the
//                       fixed-point code for a target frequency.
//   nco_actuator        a PTP hardware clock NCO (STM32-class: the clock advances by a
//                       fixed increment each time a 32-bit accumulator, incremented by
//                       an addend every bus cycle, overflows; frequency proportional to
//                       the addend): the addend for a fractional frequency, dithered by
//                       sigma_delta so the average rate is exact far below one addend
//                       step (~1/addend0).
//   learned_feedforward<N>  a linear model of a correction from N features (temperature,
//                       its square, supply voltage, ...) learned by RLS.
#pragma once

#include <cstdint>

#include <vtr/estimation/regression.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/linalg/linalg.hpp>

namespace vtr::servo {

template <unsigned Order = 1>
class sigma_delta {
  static_assert(Order == 1 || Order == 2, "sigma_delta: order 1 or 2");

public:
  // Codes in [code_min, code_max]; requests have frac_bits fraction bits (<= 30).
  constexpr sigma_delta(std::int64_t code_min, std::int64_t code_max, unsigned frac_bits) noexcept
      : lo_(code_min), hi_(code_max), f_(frac_bits) {}

  // The next code for a request (code * 2^frac_bits, fixed point).
  constexpr std::int64_t next(std::int64_t request) noexcept {
    const std::int64_t one = std::int64_t{1} << f_;
    std::int64_t v = request;
    if constexpr (Order == 1)
      v += e1_;
    else
      v += 2 * e1_ - e2_;
    // Round to nearest code.
    std::int64_t code = (v + (one >> 1)) >> f_; // arithmetic shift: floor
    if (code > hi_ || code < lo_) {
      // Saturated: the request cannot be met, so carry no error (no windup, and the
      // first code after the request returns in range is already right).
      e1_ = e2_ = 0;
      return code > hi_ ? hi_ : lo_;
    }
    const std::int64_t e = v - code * one;
    e2_ = e1_;
    e1_ = e;
    return code;
  }
  constexpr void reset() noexcept { e1_ = e2_ = 0; }

private:
  std::int64_t lo_, hi_;
  unsigned f_;
  std::int64_t e1_ = 0, e2_ = 0;
};

class efc_model {
public:
  // A DAC of code_min..code_max. The model's c0 is the frequency at mid-scale (prior 0)
  // and c1 the pull from mid-scale to full-scale (prior `pull`, fractional frequency),
  // both refined by data.
  // Internally frequencies are in units of the nominal pull, so the estimator works on
  // numbers near 1 (RLS assumes unit-scale measurement noise in its gain). The prior is
  // uninformative (variance 1e6 in those units) for c0 and c1, and 1e2 for the curvature
  // c2: data at few codes, such as efc_calibration's two holds, cannot separate c0 from
  // c2, and they split the level in proportion to the prior variances (with a flat prior
  // the level spilled onto c2, review NM-11: 3.7% gain error at full scale), while data
  // spread over the range still identify c2 within a few hundred samples.
  constexpr efc_model(std::int64_t code_min, std::int64_t code_max, double pull,
                      double forgetting = 0.9999) noexcept
      : lo_(code_min), hi_(code_max), scale_(pull != 0.0 ? fmath::fabs(pull) : 1.0),
        est_(linalg::vector<3>{{0.0, pull / (pull != 0.0 ? fmath::fabs(pull) : 1.0), 0.0}},
             linalg::vector<3>{{1e6, 1e6, 1e2}}, forgetting) {}

  [[nodiscard]] constexpr double normalized(double code) const noexcept {
    const double mid = 0.5 * (static_cast<double>(lo_) + static_cast<double>(hi_));
    const double half = 0.5 * (static_cast<double>(hi_) - static_cast<double>(lo_));
    return (code - mid) / half;
  }
  // Fractional frequency predicted at a (fractional) code.
  [[nodiscard]] constexpr double frequency(double code) const noexcept {
    const double u = normalized(code);
    const auto& t = est_.theta();
    return scale_ * (t[0] + t[1] * u + t[2] * u * u);
  }
  // d frequency / d code.
  [[nodiscard]] constexpr double gain_per_code(double code) const noexcept {
    const double half = 0.5 * (static_cast<double>(hi_) - static_cast<double>(lo_));
    const auto& t = est_.theta();
    return scale_ * (t[1] + 2 * t[2] * normalized(code)) / half;
  }
  // Learns from a measured frequency at a code (averaged over the measurement interval).
  constexpr void learn(double code, double measured_frequency) noexcept {
    const double u = normalized(code);
    est_.update(linalg::vector<3>{{1.0, u, u * u}}, measured_frequency / scale_);
  }
  // Sets the gain (d frequency / d code) at a code to a value measured directly, such as
  // gpsdo::efc_dither's: the linear coefficient changes so the slope there is `gain`; the
  // curvature, and the frequency at mid-scale, stay (the frequency elsewhere moves with
  // the slope). The caller decides how fast the model moves (an estimate averaged over
  // many measurements, stepped in): a recursive update would weigh each estimate as one
  // more sample of the frequency and barely move.
  constexpr void set_gain(double code, double gain) noexcept {
    if (!fmath::isfinite(gain))
      return;
    const double u = normalized(code);
    const double half = 0.5 * (static_cast<double>(hi_) - static_cast<double>(lo_));
    auto t = est_.theta();
    t[1] = gain * half / scale_ - 2.0 * t[2] * u;
    est_.set_theta(t);
  }
  // The code (fractional) that gives frequency y, clamped to the DAC range: Newton from
  // the linear solution (the quadratic term is small for an EFC).
  [[nodiscard]] constexpr double inverse(double y_actual) const noexcept {
    const double y = y_actual / scale_;
    const auto& t = est_.theta();
    const double mid = 0.5 * (static_cast<double>(lo_) + static_cast<double>(hi_));
    const double half = 0.5 * (static_cast<double>(hi_) - static_cast<double>(lo_));
    if (t[1] == 0.0)
      return mid;
    double u = (y - t[0]) / t[1];
    for (int i = 0; i < 4; ++i) {
      const double f = t[0] + t[1] * u + t[2] * u * u - y;
      const double df = t[1] + 2 * t[2] * u;
      if (df == 0.0)
        break;
      u -= f / df;
    }
    u = u > 1.0 ? 1.0 : (u < -1.0 ? -1.0 : u);
    return mid + u * half;
  }
  // c0, c1, c2 in fractional frequency.
  [[nodiscard]] constexpr linalg::vector<3> coefficients() const noexcept {
    return scale_ * est_.theta();
  }

private:
  std::int64_t lo_, hi_;
  double scale_;
  estimation::rls<3> est_;
};

class nco_actuator {
public:
  // addend0: the addend for the nominal rate; addend values must stay within 32 bits.
  constexpr explicit nco_actuator(std::uint32_t addend0, unsigned frac_bits = 24) noexcept
      : addend0_(addend0), f_(frac_bits), sd_(0, 0xffffffff, frac_bits), last_(addend0) {}

  // The addend to program for fractional frequency y this interval. A request outside
  // the 32-bit addend range saturates at its end; a non-finite one holds the last addend
  // (the nominal one before any), so an upstream NaN does not stop the clock (review
  // NM-8: the unchecked conversion gave addend 0 for NaN and for large positive y).
  constexpr std::uint32_t addend(double y) noexcept {
    if (!fmath::isfinite(y))
      return last_;
    const double scale = static_cast<double>(std::int64_t{1} << f_);
    double request = static_cast<double>(addend0_) * (1.0 + y) * scale;
    const double top = 4294967295.0 * scale;
    request = request < 0.0 ? 0.0 : (request > top ? top : request);
    last_ = static_cast<std::uint32_t>(sd_.next(static_cast<std::int64_t>(request)));
    return last_;
  }
  // The fractional frequency the last addend realizes (exact: a ratio of integers).
  [[nodiscard]] constexpr double realized() const noexcept {
    return static_cast<double>(static_cast<std::int64_t>(last_) -
                               static_cast<std::int64_t>(addend0_)) /
           static_cast<double>(addend0_);
  }
  // The fractional frequency step of one addend count.
  [[nodiscard]] constexpr double resolution() const noexcept {
    return 1.0 / static_cast<double>(addend0_);
  }

private:
  std::uint32_t addend0_;
  unsigned f_;
  sigma_delta<1> sd_;
  std::uint32_t last_; // the nominal addend before the first request
};

template <std::size_t N>
class learned_feedforward {
public:
  constexpr explicit learned_feedforward(double forgetting = 0.999, double p0 = 1e6) noexcept
      : est_(linalg::vector<N>{}, p0, forgetting) {}
  // A prior variance per coefficient (each also caps that coefficient's covariance; see
  // estimation::rls): coefficients the features may leave unexcited, such as those of a
  // temperature that does not move, take only small steps toward absorbing the constant
  // instead of a large gain. Nothing pulls them back to zero: a small variance slows
  // the drift, it does not prevent it.
  constexpr learned_feedforward(double forgetting, const linalg::vector<N>& prior_variance) noexcept
      : est_(linalg::vector<N>{}, prior_variance, forgetting) {}
  [[nodiscard]] constexpr double predict(const linalg::vector<N>& features) const noexcept {
    return linalg::dot(features, est_.theta());
  }
  // Learns that `features` came with `target` (for example the frequency residual the
  // feedback loop had to correct at this temperature).
  constexpr void learn(const linalg::vector<N>& features, double target) noexcept {
    est_.update(features, target);
  }
  [[nodiscard]] constexpr const linalg::vector<N>& coefficients() const noexcept {
    return est_.theta();
  }

private:
  estimation::rls<N> est_;
};

} // namespace vtr::servo
