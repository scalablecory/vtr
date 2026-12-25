// A compression curve that gives the factor itself (decision 0247 item 11): what is loud
// comes down by the curve, and all of it goes up by the make-up gain.
//
//   const auto voice = leveler::prepare({.threshold_db = -40, .makeup_db = 18});
//   sample *= voice->gain(level_db);
//
// It is `prepared_compression` with a gain, and a type of its own because the users of that
// one (a band of `audio-dynamics`) have no place for a make-up gain, and would drop it
// without a word. Pure functions: no allocation, nothing thrown.
#pragma once
#include <expected>
#include <vtr/gain_curve/compression.hpp>

namespace vtr::gain_curve {
// The fields of `compression`, but with room for as much reduction as the curve asks for,
// and the gain that all of it gets.
struct leveling {
  double threshold_db = -24, ratio = 3, knee_db = 6, range_db = 120, makeup_db = 0;
  friend bool operator==(const leveling&, const leveling&) = default;
};

// A checked curve.
class leveler {
public:
  // `invalid_parameter` where `compression` has it, and for a make-up gain that is no
  // number or beyond 120 dB either way.
  static std::expected<leveler, error> prepare(leveling how) noexcept {
    const auto curve = prepared_compression::prepare({.threshold_db = how.threshold_db,
                                                      .ratio = how.ratio,
                                                      .knee_db = how.knee_db,
                                                      .range_db = how.range_db});
    if (!curve || !(fmath::fabs(how.makeup_db) <= 120))
      return std::unexpected(error::invalid_parameter);
    return leveler(*curve, how.makeup_db);
  }

  // What the curve does to a level, in decibels: the make-up gain less the reduction.
  // Any level is right: minus infinity (silence) is under every threshold and is not
  // reduced, and so is a level that is no number.
  [[nodiscard]] double gain_db(double level_db) const noexcept {
    const double most = 1e300; // plus infinity is reduced by the whole range
    const auto cut = curve_.reduction(level_db < most ? level_db : most);
    return level_db > -most && cut ? makeup_db_ - *cut : makeup_db_;
  }
  // The same as a factor for the samples; always finite and above 0.
  [[nodiscard]] double gain(double level_db) const noexcept {
    const double by = gain_db(level_db);
    return by == 0 ? 1 : fmath::exp(by * 0.1151292546497022842);
  }

private:
  leveler(prepared_compression curve, double makeup_db) noexcept
      : curve_(curve), makeup_db_(makeup_db) {}
  prepared_compression curve_;
  double makeup_db_;
};
} // namespace vtr::gain_curve
