// A value between two steps of the hardware (decision 0249): asked for 3.1 it gives mostly
// 3 and one time in ten a 4, so that the average is right.
//
//   servo::between_steps led(0, 255);
//   pwm.write(led.next(3.1)); // many times a second
//
// It is sigma_delta<1> (actuator.hpp) with the arithmetic of fractions done. Something slow
// has to smooth the steps: an eye, or a filter behind a DAC.
#pragma once

#include <cstdint>

#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/servo/actuator.hpp>

namespace vtr::servo {

// Whole steps whose average is a value with a fraction.
class between_steps {
public:
  // The hardware's steps, from `lowest` to `highest`: within 32 bits to either side of zero,
  // and in this order, or the program stops.
  constexpr between_steps(std::int64_t lowest, std::int64_t highest) noexcept
      : steps_(lowest, highest, fraction_bits), lowest_(static_cast<double>(lowest)),
        highest_(static_cast<double>(highest)), last_(lowest) {
    constexpr std::int64_t most = std::int64_t{1} << 32;
    VTR_ASSERT(-most <= lowest && lowest <= highest && highest <= most);
  }

  // The step to give the hardware now. The error is carried to the next, so the average over
  // many calls is `wanted`, however it changes meanwhile. A value beyond an end gives that
  // end; one that is no number gives the last step again (the lowest before any).
  constexpr std::int64_t next(double wanted) noexcept {
    if (!fmath::isnan(wanted)) {
      const double within = wanted < lowest_ ? lowest_ : wanted > highest_ ? highest_ : wanted;
      last_ = steps_.next(static_cast<std::int64_t>(within * (std::int64_t{1} << fraction_bits)));
    }
    return last_;
  }

private:
  static constexpr unsigned fraction_bits = 30;
  sigma_delta<1> steps_;
  double lowest_, highest_;
  std::int64_t last_;
};

} // namespace vtr::servo
