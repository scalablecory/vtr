// How large an error of a receiver is that lasts from pulse to pulse, as satellites and
// their reflections make it, found from what surprises the clock's filter (decision 0249).
//
// Each surprise is multiplied by the one four seconds before. Errors that are independent
// cancel in the average of that, and lasting ones leave their square. The average goes back
// over four hours, and begins with an error as large as the receiver's jitter, which counts
// as ten minutes: what is not known yet is not called small.
//
// An error that never changes, such as a cable, is in no surprise. Nothing finds it here.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <vtr/fmath/fmath.hpp>

namespace vtr::gpsdo {

// The search. Times in seconds, one call each second.
class lasting_error {
public:
  // `jitter` is that of the receiver, one standard deviation.
  constexpr explicit lasting_error(double jitter) noexcept
      : jitter_(jitter), square_(jitter * jitter), an_hour_ago_{square_, square_} {}

  // A second whose pulse was `surprise` from where the filter expected it. A wild one counts
  // as five standard deviations.
  constexpr void add(double surprise) noexcept {
    const double most = 5 * fmath::sqrt(jitter_ * jitter_ + (square_ > 0 ? square_ : 0));
    const double seen = surprise < -most ? -most : surprise > most ? most : surprise;
    double& before = last_[seconds_ % last_.size()];
    if (seconds_ >= last_.size()) {
      weight_ = weight_ < memory ? weight_ + 1 : memory;
      square_ += (seen * before - square_) / weight_;
    }
    before = seen;
    if (++seconds_ % 1800 == 0) {
      an_hour_ago_[1] = an_hour_ago_[0];
      an_hour_ago_[0] = square_;
    }
  }

  // Its size as far as it is known now, one standard deviation.
  [[nodiscard]] constexpr double found() const noexcept { return root(square_); }
  // What a clock may allow for: no more than it had found half an hour to an hour ago, so
  // that a receiver that begins to lie does not teach it to believe the lie.
  [[nodiscard]] constexpr double believed() const noexcept {
    return root(square_ < an_hour_ago_[1] ? square_ : an_hour_ago_[1]);
  }

private:
  static constexpr double root(double square) noexcept {
    return square > 0 ? fmath::sqrt(square) : 0;
  }
  static constexpr double memory = 14'400;

  double jitter_;
  double square_;       // the average of the products; noise can take it below zero
  double weight_ = 600; // the products in it
  std::array<double, 4> last_{};
  std::array<double, 2> an_hour_ago_; // square_ at the last two half hours
  std::size_t seconds_ = 0;
};

} // namespace vtr::gpsdo
