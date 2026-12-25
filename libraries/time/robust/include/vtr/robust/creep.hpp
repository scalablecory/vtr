// creep: finds a change so small that every single reading still looks normal, by a value that
// keeps being high or low. It is `cusum` (<vtr/robust/change.hpp>, Page's test) in the unit of
// the readings, and it numbers them itself.
#pragma once

#include <cstdint>
#include <optional>

#include <vtr/core/panic.hpp>
#include <vtr/fmath/sqrt.hpp>
#include <vtr/robust/change.hpp>

namespace vtr::robust {

// What the readings are when all is well, in their own unit. `usual` and `spread` have to be
// given; the other two are for tuning.
struct creep_config {
  double usual = 0;   // the average
  double spread = 0;  // one standard deviation
  double ignore = .5; // changes up to twice this many spreads are not looked for
  double call = 8;    // the spreads that have to add up before it calls: with fewer it calls
                      // sooner, and more often for nothing

  // All finite, `spread` and `call` more than zero, `ignore` zero or more.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return fmath::isfinite(usual) && fmath::isfinite(spread) && spread > 0 &&
           fmath::isfinite(ignore) && ignore >= 0 && fmath::isfinite(call) && call > 0;
  }
};

// A change that was found.
struct change {
  double by = 0;                  // the readings are higher by about so much; negative: lower
  std::uint64_t readings_ago = 0; // it began with the reading so many back, this one counted
};

// The watch over one source of readings.
class creep {
public:
  // A configuration that is not valid() stops the program.
  constexpr explicit creep(const creep_config& config) noexcept
      : config_(config), sums_(config.ignore, config.call) {
    VTR_ASSERT(config.valid());
  }

  // Takes a reading; returns a change when enough has added up, and begins again from zero, so
  // a change that stays is found again and again. A NaN or an infinity is a hole: it is
  // counted, and the readings on both sides are neighbours. Leave out what an outlier test
  // throws out: one such reading is enough for a call.
  [[nodiscard]] constexpr std::optional<change> add(double reading) noexcept {
    if (!fmath::isfinite(reading)) {
      ++not_numbers_;
      return std::nullopt;
    }
    const auto alarm = sums_.add((reading - config_.usual) / config_.spread, taken_++);
    if (alarm.direction == 0)
      return std::nullopt;
    return change{.by = alarm.shift * config_.spread, .readings_ago = taken_ - alarm.onset};
  }

  // The NaNs and infinities since the start.
  [[nodiscard]] constexpr std::uint64_t not_numbers() const noexcept { return not_numbers_; }

private:
  creep_config config_;
  cusum sums_;
  std::uint64_t taken_ = 0; // the readings that were numbers
  std::uint64_t not_numbers_ = 0;
};

} // namespace vtr::robust
