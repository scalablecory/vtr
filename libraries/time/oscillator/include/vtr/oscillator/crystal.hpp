// crystal: learns how a clock's rate follows the temperature while a better clock is there,
// and predicts the rate afterwards, with how sure that is.
//
//   oscillator::crystal clock({.kind = oscillator::watch_crystal,
//                              .compared_to = timebase::ms(1)}); // how well you compare
//   clock.compare({.at = timebase::s(600), .offset = off, .celsius = 21.5});
//   const auto cold = clock.predict(timebase::s(86'400), 5);     // the rate, at 5 C
//   cold.rate, cold.within, cold.seen
//
// The rate is taken for a parabola over the temperature, with ageing and a wander besides:
//
//   rate = r + a (t - now) + b (T - 25) + c (T - 25)^2
//
// A Kalman filter (<vtr/estimation/kalman.hpp>) learns it from the offsets themselves, the
// offset being its fifth state. The error of a comparison then stays in that comparison;
// `model` (model.hpp) learns from the differences of two, where it is in both.
//
// A thermometer that jitters where the temperature stays teaches that the rate does not follow
// the temperature. How much of what the usual crystal of the kind does may be missed that way
// is the share of the readings' variance that is the thermometer's own (the attenuation of a
// regression by errors in its variable), and `within` is wider by it.
#pragma once

#include <cstdint>

#include <vtr/core/panic.hpp>
#include <vtr/estimation/clock_model.hpp>
#include <vtr/estimation/kalman.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::oscillator {

// What is known of a crystal by its kind. Two crystals in three are no further from the usual
// one than each `..._spread`; the usual one is right at 25 C, and does not age.
struct crystal_kind {
  timebase::parts at_room_spread;            // of its rate at 25 C
  timebase::parts ageing_spread;             // of what a day adds to the rate
  timebase::parts per_kelvin_spread;         // of what a kelvin adds to it, near 25 C
  timebase::parts per_kelvin_squared;        // how the curve bends, usually
  timebase::parts per_kelvin_squared_spread; // and how far from that one may be
  estimation::clock_noise wanders;           // q1 and q2: what no thermometer sees
};

// The 32,768 Hz tuning fork of a watch, a logger or a clock chip. Such parts' data sheets
// print 20 ppm when new, 3 ppm in the first year, and a curve of -0.034 ppm/K^2, 0.006 more or
// less, with its top at 25 C, 5 more or less: 2 x 0.034 x 5 is 0.34 ppm for a kelvin. This
// allows for somewhat worse ones. The wander is on none: an order of magnitude.
inline constexpr crystal_kind watch_crystal{
    .at_room_spread = timebase::per_million(30),
    .ageing_spread = timebase::per_billion(10),
    .per_kelvin_spread = timebase::per_million(0.25),
    .per_kelvin_squared = timebase::per_million(-0.034),
    .per_kelvin_squared_spread = timebase::per_million(0.006),
    .wanders = {.q1 = 1e-18, .q2 = 1e-22},
};

// Which crystal it is, and how good the comparisons are.
struct crystal_config {
  timebase::required<crystal_kind> kind;
  timebase::required<timebase::fine_duration> compared_to; // one standard deviation of an error
  // The same for the thermometer, in kelvin: by how much it jitters. That it shows too much,
  // always the same, does no harm.
  double thermometer = 0.1;

  // Finite, `compared_to` and the kind's first two spreads more than zero, no spread negative.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const crystal_kind& one = *kind;
    const auto bound = [](double value) { return value >= 0 && fmath::isfinite(value); };
    const double error = (*compared_to).seconds();
    return error > 0 && error * error > 0 && bound(error * error) &&
           one.at_room_spread.fraction() > 0 && bound(one.at_room_spread.fraction()) &&
           one.ageing_spread.fraction() > 0 && bound(one.ageing_spread.fraction()) &&
           bound(one.per_kelvin_spread.fraction()) && one.per_kelvin_squared.finite() &&
           bound(one.per_kelvin_squared_spread.fraction()) && bound(one.wanders.q1) &&
           bound(one.wanders.q2) && thermometer >= 0 && thermometer < 1e3;
  }
};

// One look at the clock and at the better one.
struct comparison {
  timebase::fine_duration at;                  // since any moment, always the same one
  timebase::required<timebase::offset> offset; // how far the clock was ahead
  // The temperature since the comparison before, on average. Without a thermometer leave it
  // out each time.
  double celsius = 25;
};

// The rate at a time and a temperature.
struct prediction {
  timebase::rate rate;
  timebase::parts within; // the truth is so near, 19 times in 20
  // The temperature was among those of the comparisons, or a kelvin from one. Otherwise the
  // answer is the curve's, which a real crystal follows closely but not exactly.
  bool seen = false;
};

// The model of one crystal: see the head of this file.
class crystal {
public:
  // It stops the program with a configuration that is not valid().
  constexpr explicit crystal(const crystal_config& config) noexcept
      : wanders_(in_millionths((*config.kind).wanders)), error_(square(config.compared_to)),
        jitters_(config.thermometer * config.thermometer),
        bends_((*config.kind).per_kelvin_squared.per_million()),
        slopes_(square((*config.kind).per_kelvin_spread)) {
    VTR_ASSERT(config.valid());
    const crystal_kind& kind = *config.kind;
    // The offset is known with the first comparison; until then nothing depends on it.
    const bool sound = filter_.init(
        {{0, 0, 0, 0, kind.per_kelvin_squared.per_million()}},
        matrix::diagonal({error_, square(kind.at_room_spread), square(kind.ageing_spread),
                          square(kind.per_kelvin_spread),
                          square(kind.per_kelvin_squared_spread)}));
    VTR_ASSERT(sound);
  }

  // Learns from a comparison. True, unless it cannot be used: a value that is no number, or a
  // time that is not after the last one. Those are left out and counted; the next one's
  // temperature is then that of the time since the last one used.
  constexpr bool compare(const comparison& seen) noexcept {
    const double at = seen.at.seconds(), off = (*seen.offset).ahead().seconds();
    if (!fmath::isfinite(at) || !fmath::isfinite(off) || !(fmath::fabs(seen.celsius) < 1e3) ||
        (count_ > 0 && !(at > last_))) {
      ++left_out_;
      return false;
    }
    if (count_++ == 0) {
      first_ = off;
      last_ = at;
      return true;
    }
    if (count_ == 2 || seen.celsius < lowest_)
      lowest_ = seen.celsius;
    if (count_ == 2 || seen.celsius > highest_)
      highest_ = seen.celsius;
    const double seconds = at - last_, warmer = seen.celsius - room;
    last_ = at;
    time_ += seconds;
    const double from_average = warmer - average_;
    average_ += from_average * (seconds / time_); // exact for the first: `missed` needs its 0
    spread_ += seconds * from_average * (warmer - average_);
    pass(seconds, warmer);
    filter_.update({{1, 0, 0, 0, 0}}, off - first_, error_);
    return true;
  }

  // The rate at a time, also one to come, and a temperature. Before the first two comparisons
  // it is that of the usual crystal, within what the kind may be.
  [[nodiscard]] constexpr prediction predict(timebase::fine_duration at,
                                             double celsius = room) const noexcept {
    const double later = at.seconds() - last_, warmer = celsius - room;
    const linalg::vector<5> what{{0, 1, later / day, warmer, warmer * warmer}};
    const double variance = linalg::dot(what, filter_.covariance() * what) +
                            wanders_.q2 * fmath::fabs(later) + missed(warmer);
    prediction made;
    made.rate = timebase::fast(timebase::per_million(linalg::dot(what, filter_.state())));
    made.within = timebase::per_million(2 * fmath::sqrt(variance));
    made.seen = count_ >= 2 && celsius >= lowest_ - 1 && celsius <= highest_ + 1;
    return made;
  }

  // The comparisons used, and those left out.
  [[nodiscard]] constexpr std::uint64_t count() const noexcept { return count_; }
  [[nodiscard]] constexpr std::uint64_t left_out() const noexcept { return left_out_; }

private:
  // The states: the offset since the first comparison (s), the rate at 25 C now (1e-6), what
  // a day adds to it, and what a kelvin and its square do.
  using matrix = linalg::matrix<5, 5>;
  static constexpr double room = 25, day = 86'400;

  static constexpr double square(timebase::parts sigma) noexcept {
    return sigma.per_million() * sigma.per_million();
  }
  static constexpr double square(timebase::fine_duration sigma) noexcept {
    return sigma.seconds() * sigma.seconds();
  }
  static constexpr estimation::clock_noise in_millionths(estimation::clock_noise noise) noexcept {
    noise.q1 *= 1e12;
    noise.q2 *= 1e12;
    return noise;
  }

  // The square of what the thermometer's jitter may have hidden between the average temperature
  // and this one, in the usual crystal. Nothing, if it always showed the same.
  [[nodiscard]] constexpr double missed(double warmer) const noexcept {
    if (spread_ == 0)
      return 0;
    const double own = jitters_ * time_, share = spread_ > own ? own / spread_ : 1;
    const double slope = 2 * bends_ * average_, far = share * (warmer - average_);
    return far * far * (slopes_ + slope * slope);
  }

  // `seconds` go by at `warmer` kelvin above room temperature.
  constexpr void pass(double seconds, double warmer) noexcept {
    const double gains = seconds * 1e-6; // of one millionth, in this time
    auto moves = matrix::identity();
    moves(0, 1) = gains;
    moves(0, 2) = gains * seconds / day / 2;
    moves(0, 3) = gains * warmer;
    moves(0, 4) = gains * warmer * warmer;
    moves(1, 2) = seconds / day;
    const auto noise = estimation::clock_process_noise2(wanders_, seconds);
    const auto& now = filter_.state();
    const double by_a_kelvin = gains * (now[3] + 2 * now[4] * warmer);
    matrix more;
    more(0, 0) = noise(0, 0) * 1e-12 + by_a_kelvin * by_a_kelvin * jitters_;
    more(0, 1) = more(1, 0) = noise(0, 1) * 1e-6;
    more(1, 1) = noise(1, 1);
    filter_.predict(moves, more);
  }

  estimation::clock_noise wanders_;
  double error_;          // of a comparison, s^2
  double jitters_;        // the thermometer, K^2
  double bends_, slopes_; // of the kind: the usual curve, 1e-6/K^2; the slope's spread, squared
  estimation::ud_kalman<5> filter_;
  double first_ = 0, last_ = 0;     // the first offset; the time of the last comparison, s
  double lowest_ = 0, highest_ = 0; // the temperatures so far, from the second comparison on
  // The temperatures' average (K above room temperature), and their squared distances from it
  // times the seconds that each held; all the seconds.
  double average_ = 0, spread_ = 0, time_ = 0;
  std::uint64_t count_ = 0, left_out_ = 0;
};

} // namespace vtr::oscillator
