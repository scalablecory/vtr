// clock_filter: how far a clock is ahead, and how fast it runs, from readings that are each
// wrong by some amount: over a network, from a receiver, by hand. It says how sure it is, also
// while no reading comes, leaves out what cannot be, and begins again when the clock was set.
//
//   estimation::clock_filter clock({.kind = estimation::plain_crystal,
//                                   .offset_within = timebase::s(1),
//                                   .rate_within = timebase::per_million(100)});
//   clock.pass(timebase::s(60));                              // time goes by
//   clock.add(offset, {.jitter = timebase::ms(5)});           // a reading
//   clock.now(), clock.within()                               // the best answer
//
// It is a Kalman filter of two states (<vtr/estimation/kalman.hpp>) with the clock model of
// <vtr/estimation/clock_model.hpp>; a third state, the ageing, is what `gpsdo` adds.
#pragma once

#include <cstdint>

#include <vtr/core/panic.hpp>
#include <vtr/estimation/clock_model.hpp>
#include <vtr/estimation/kalman.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::estimation {

// How the crystal of a computer or a small board wanders while it warms and cools with the
// room: its rate by about 0.25 millionths in a minute and 2 in an hour. For a better clock
// give the filter what `fit_noise` finds.
inline constexpr clock_noise plain_crystal{.q1 = 1e-10, .q2 = 1e-15};

// What is known of a clock before its first reading. All three have to be given.
struct clock_filter_config {
  timebase::required<clock_noise> kind; // how it wanders; q1 and q2 are used
  // How far it may be off from right, and how fast or slow it may run: 19 clocks in 20 are
  // within this.
  timebase::required<timebase::fine_duration> offset_within;
  timebase::required<timebase::parts> rate_within;

  // Both bounds are finite and more than zero, the noises finite, none negative and not both
  // zero.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const clock_noise& wanders = *kind;
    const auto real = [](double value) { return value > 0 && fmath::isfinite(value); };
    return real((*offset_within).seconds()) && real((*rate_within).fraction()) && wanders.q1 >= 0 &&
           wanders.q2 >= 0 && real(wanders.q1 + wanders.q2);
  }
};

// What became of a reading.
enum class reading : std::uint8_t {
  used,
  left_out,      // it is no number, or far from what can be
  started_again, // so were the seven before it: they are believed, and the clock was set
};

// How good one reading is.
struct reading_quality {
  timebase::required<timebase::fine_duration> jitter; // one standard deviation of its error
};

// The filter of one clock: see the head of this file.
class clock_filter {
public:
  // It stops the program with a configuration that is not valid(): a bound of zero would be a
  // clock that is known exactly.
  constexpr explicit clock_filter(const clock_filter_config& config) noexcept
      : wanders_(config.kind), rate_within_(config.rate_within) {
    VTR_ASSERT(config.valid());
    begin(0, (*config.offset_within).seconds() / 2);
  }

  // Time goes by, a minute or a week. A negative time, or one that is no number, is refused
  // and counted.
  constexpr void pass(timebase::fine_duration time) noexcept {
    const double seconds = time.seconds();
    if (!(seconds >= 0) || !time.finite()) {
      ++refused_;
      return;
    }
    if (seconds > 0)
      filter_.predict(clock_transition2(seconds), clock_process_noise2(wanders_, seconds));
  }

  // A reading of how far the clock is ahead at this moment. One that is five standard
  // deviations from what the filter expects is left out, but not the eighth in a row: the
  // filter begins again from it, with the rate unknown. One that is no number, or whose jitter
  // is not more than zero, is left out and says nothing.
  constexpr reading add(timebase::offset seen, const reading_quality& quality) noexcept {
    const double off = seen.ahead().seconds(), jitter = (*quality.jitter).seconds();
    const double variance = jitter * jitter;
    if (!fmath::isfinite(off) || !(jitter > 0) || !(variance > 0) || !fmath::isfinite(variance)) {
      ++left_out_;
      return reading::left_out;
    }
    const linalg::vector<2> offset_only{{1, 0}};
    const auto expected = filter_.preview(offset_only, off, variance);
    if (expected.residual * expected.residual > 25 * expected.variance) {
      if (++in_a_row_ < 8) {
        ++left_out_;
        return reading::left_out;
      }
      begin(off, jitter);
      return reading::started_again;
    }
    in_a_row_ = 0;
    filter_.update(offset_only, off, variance);
    return reading::used;
  }

  // How far the clock is ahead now, and how fast it runs.
  [[nodiscard]] constexpr timebase::offset now() const noexcept {
    return timebase::ahead(timebase::s(filter_.state()[0]));
  }
  [[nodiscard]] constexpr timebase::rate rate() const noexcept {
    return timebase::fast(timebase::parts::from_fraction(filter_.state()[1]));
  }
  // The truth is within so much of each, 19 times in 20, if the readings' errors are their own
  // and as large as was said. What they have in common, a network that is slower in one
  // direction, no filter can see.
  [[nodiscard]] constexpr timebase::fine_duration within() const noexcept {
    return timebase::s(2 * fmath::sqrt(filter_.variance(0)));
  }
  [[nodiscard]] constexpr timebase::parts rate_within() const noexcept {
    return timebase::parts::from_fraction(2 * fmath::sqrt(filter_.variance(1)));
  }

  // The readings left out, and the calls of pass() refused, since the start.
  [[nodiscard]] constexpr std::uint64_t left_out() const noexcept { return left_out_; }
  [[nodiscard]] constexpr std::uint64_t refused() const noexcept { return refused_; }

private:
  // `sigma` of the offset; the rate is as unknown as at the start.
  constexpr void begin(double off, double sigma) noexcept {
    const double rate = rate_within_.fraction() / 2;
    filter_ = {};
    const bool sound =
        filter_.init({{off, 0}}, linalg::matrix<2, 2>::diagonal({sigma * sigma, rate * rate}));
    VTR_ASSERT(sound); // a bound so small that its square is zero
    in_a_row_ = 0;
  }

  clock_noise wanders_;
  timebase::parts rate_within_;
  ud_kalman<2> filter_; // the offset, s, and the rate
  int in_a_row_ = 0;    // left out for being far off, since the last one used
  std::uint64_t left_out_ = 0, refused_ = 0;
};

} // namespace vtr::estimation
