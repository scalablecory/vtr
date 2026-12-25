// Which of two receivers is off, by the word of the quartz that both are read against.
//
// When two receivers part, one of them follows the time and the other does not, and the quartz
// knows neither. But it keeps a rate for some minutes, as well as its data sheet says. So of
// each receiver we look at how the quartz seems to run against it: how much further it went
// in the last stretch than in the one before. Against the good receiver that is what a
// quartz of its kind does; against the other one the parting is in it too. That tells if the
// parting is larger than what the quartz does by itself, by six times: then a wrong name
// would need the quartz three standard deviations off.
//
// A drift slower than that has no name. The stretches are 1, 2, 4, ... 32 minutes long: a
// quartz is at its best over some minutes, and a poor one sooner than a good one.
#pragma once

#include <array>
#include <cstddef>

#include <vtr/estimation/clock_model.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::gpsdo::detail {

// Compares two receivers through the quartz: see the head of this file.
class third_witness {
public:
  static constexpr double sure = 6;       // the parting, in standard deviations
  static constexpr double plausible = 3;  // what the quartz may be off against the good one
  static constexpr int minute = 60;       // seconds in a mean
  static constexpr std::size_t kept = 64; // minutes looked back: two stretches of 32

  // Another pair, or the first: nothing is known.
  void forget() noexcept {
    minutes_ = 0;
    second_ = heard_ = 0;
    sum_ = {};
    guilty_ = -1;
    apart_ = 0;
    close_ = false;
  }

  // Once a second. The rate of the quartz was changed by `steered` since the last call, and
  // `first` and `second` are its time at the two pulses, s. Without `calm`, in a second in
  // which one of them jumped, apart() stays.
  void add(double steered, double first, double second, bool calm) noexcept {
    if (calm) {
      // The mean of the last seconds: no more of them, or two that part fast are further
      // apart than it says.
      apart_ += (first - second - apart_) / (close_ ? 4.0 : 1.0);
      close_ = true;
    }
    sum_[0] += first - (phase_ + rate_ + steered);
    sum_[1] += second - (phase_ + rate_ + steered);
    ++heard_;
    pass(steered);
  }

  // The same for a second without both pulses.
  void pass(double steered) noexcept {
    rate_ += steered;
    phase_ += rate_;
    if (++second_ < minute)
      return;
    if (heard_ < minute / 2) { // a hole: the minutes before it do not count on
      const double was = apart_;
      const bool close = close_;
      forget();
      apart_ = was;
      close_ = close;
      return;
    }
    for (std::size_t who = 0; who < 2; ++who)
      means_[minutes_ % means_.size()][who] = sum_[who] / heard_;
    ++minutes_;
    sum_ = {};
    second_ = heard_ = 0;
  }

  // After a minute's last second: compares, for a quartz that wanders so, and two receivers
  // whose means over a minute have these variances (s^2).
  void judge(const estimation::clock_noise& wanders, const std::array<double, 2>& noise) noexcept {
    if (second_ != 0 || minutes_ == 0)
      return;
    double best = sure;
    for (std::size_t span = 1; 2 * span <= kept && 2 * span < minutes_; span *= 2) {
      const double t = static_cast<double>(span) * minute;
      // The variance of that difference is 2 t^2 times the Allan variance.
      const double own = 2 * t * t * (wanders.q1 / t + wanders.q2 * t / 3);
      const std::array<double, 2> further{turned(0, span), turned(1, span)};
      const double parted =
          fmath::fabs(further[0] - further[1]) / fmath::sqrt(own + 6 * (noise[0] + noise[1]));
      if (parted < best)
        continue;
      const std::size_t good = fmath::fabs(further[0]) < fmath::fabs(further[1]) ? 0 : 1;
      if (fmath::fabs(further[good]) > plausible * fmath::sqrt(own + 6 * noise[good]))
        continue; // neither is as the quartz should be
      best = parted;
      guilty_ = 1 - static_cast<int>(good);
    }
  }

  // Which of the two is off, 0 or 1; -1 while that cannot be told.
  [[nodiscard]] int guilty() const noexcept { return guilty_; }
  // How far they are apart, s.
  [[nodiscard]] double apart() const noexcept { return fmath::fabs(apart_); }

private:
  // How much further the quartz went against one of them in the last stretch than before.
  [[nodiscard]] double turned(std::size_t who, std::size_t span) const noexcept {
    const auto at = [&](std::size_t back) {
      return means_[(minutes_ - 1 - back) % means_.size()][who];
    };
    return at(0) - 2 * at(span) + at(2 * span);
  }

  double rate_ = 0, phase_ = 0;                         // what the steering did, summed
  std::array<double, 2> sum_{};                         // of the minute that runs
  int second_ = 0, heard_ = 0;                          // its seconds, and those with both
  std::array<std::array<double, 2>, kept + 1> means_{}; // the last minutes, a ring
  std::size_t minutes_ = 0;                             // put into it
  int guilty_ = -1;
  double apart_ = 0;
  bool close_ = false; // apart_ has a value
};

} // namespace vtr::gpsdo::detail
