// Contour as one effect with a listener's two knobs, in decibels (decision 0247 item 20):
//
//   apply(band, contour::enhancer{.bass_db = 5, .treble_db = 4, .hold = true});
//   chain sound{stereo(48000), contour::enhancer{}};      // while it plays; `set` turns a knob
//   sound.set_strength(0.5);                              // half of it, from 0 to 1
//
// It is the four filters of model.hpp and nothing else: `knobs_for` finds the two resistances
// that give the decibels, and the level is raised so that 1000 Hz stays as loud as it was. With
// `hold`, a band of `audio-dynamics` holds the bass back where it gets loud.
//
// What the two knobs should sound like is open: the parts are the research's assumption, and
// `hold`'s numbers are a first proposal.
#pragma once
#include <algorithm>
#include <array>
#include <expected>
#include <span>
#include <vtr/audio/band.hpp>
#include <vtr/audio/effects.hpp>
#include <vtr/audio/error.hpp>
#include <vtr/audio/sections.hpp>
#include <vtr/contour/model.hpp>
#include <vtr/filter_design/response.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::contour {
namespace detail {
template <unsigned Room>
class running_enhancer;
}

// The pitches at which the two knobs are measured, against 1000 Hz. The high one is lower at a
// low sample rate: near half of the rate a digital filter has nothing left to give.
inline constexpr double bass_hz = 60, middle_hz = 1000;
constexpr double treble_hz(double rate) noexcept { return std::min(16000.0, 0.4 * rate); }

// The effect, for a chain at 10,000 to 192,000 samples a second. A knob beyond what `range`
// says stands at its stop, as a real one does. One that is no number is refused.
struct enhancer {
  double bass_db = 5;   // what 60 Hz gets
  double treble_db = 4; // what 16 kHz gets, or two fifths of the sample rate if that is less
  bool hold = false;    // whether the bass is held back where it is loud

  friend constexpr bool operator==(const enhancer&, const enhancer&) = default;
  [[nodiscard]] constexpr const char* name() const noexcept { return "contour enhancer"; }
  // For the text of a refusal.
  [[nodiscard]] static constexpr const char* rates() noexcept { return "10000 to 192000"; }
  template <unsigned Room>
  using running = detail::running_enhancer<Room>;
};
// What `hold` does, for a program that wants to do it otherwise: `hold_back` in the same chain.
constexpr audio::held_band held_bass() noexcept {
  return audio::hold_back(
      audio::hertz(60),
      {.q = 0.7, .threshold = audio::decibels(-25), .ratio = 3, .most = audio::decibels(6)});
}

namespace detail {
// How far a knob is turned, from 0 to 1, in even steps of the resistance's logarithm: that is
// how the ear hears it.
inline double knob_at(double turned) noexcept {
  if (turned >= 1)
    return 1;
  // From 200 ohms to 100100, whose quotient has this logarithm.
  return std::clamp((200 * fmath::exp(turned * 6.2156075723900442) - 200) / 99900, 0.0, 1.0);
}
// How loud `hz` comes out of the filters of `prepare` against the middle, in decibels, without
// designing them: a turn of the knobs asks for it up to 144 times. The bilinear transform gives
// a pitch what the analog circuit gives to a higher one, so the circuit's formulas are enough,
// those of `prepare`. The bass knob is in the first filter only and the treble knob in the
// others, so each has a share of its own, and the two add up.
class levels {
public:
  // `rate` is one that `prepare` takes.
  levels(double rate, double hz) noexcept
      : pitch_(analog(rate, hz)), middle_(analog(rate, middle_hz)) {}
  // The share of each knob, from 0 to 1.
  [[nodiscard]] double bass_db(double knob) const noexcept {
    return decibels(front(knob, pitch_) / front(knob, middle_));
  }
  [[nodiscard]] double treble_db(double knob) const noexcept {
    return decibels(rest(knob, pitch_) / rest(knob, middle_));
  }

private:
  // The square of the analog pitch, in radians a second.
  static double analog(double rate, double hz) noexcept {
    const double half = fmath::pi * (hz / rate);
    const double pitch = 2 * rate * fmath::sin(half) / fmath::cos(half);
    return pitch * pitch;
  }
  static double decibels(double power) noexcept {
    return 4.3429448190325182765 * fmath::log(power); // 10 / ln 10
  }
  // Powers at the squared pitch `w2`: |H(i w)|^2 of the first filter, and of the others.
  static double front(double knob, double w2) noexcept {
    using namespace circuit;
    const double rb = 200 + 99900 * knob, up = rb * c5;
    const double first = r7 * c5 + c1 * (rb + r1) + rb * c5;
    const double second = r7 * c5 * c1 * (rb + r1) + rb * c5 * r1 * c1;
    const double real = 1 - second * w2;
    return up * up * w2 / (real * real + first * first * w2);
  }
  static double rest(double knob, double w2) noexcept {
    using namespace circuit;
    const double rt = 200 + 99900 * knob;
    const double a = r3 * (c3 + c6), b = (r6 + rt) * c4, c = r4 * c3, d = r3 * c6, e = rt * c4;
    const double real = 1 - (a * b + c * (d + e)) * w2, side = (a + b + c) - c * d * e * w2;
    // What does not depend on the knob stands beside it: the shaping's rise and the coupling.
    return w2 * (1 + a * a * w2) * (1 + b * b * w2) / (real * real + side * side * w2) *
           (w2 / (1 + load * load * w2));
  }

  double pitch_, middle_;
};
// The level at `hz` against the middle, with the knobs from 0 to 1.
inline double over_middle(double rate, controls knobs, double hz) noexcept {
  const levels at(rate, hz);
  return at.bass_db(knobs.bass) + at.treble_db(knobs.treble);
}
// Where `value`, which goes one way only from `low` to `high`, is `wanted`; the nearer end if
// it is nowhere. To a thousandth, with at most 24 calls (regula falsi, the Illinois variant).
template <class Value>
double where(double wanted, double low, double high, Value value) noexcept {
  const double first = value(low), last = value(high);
  if ((first < wanted) == (last < wanted))
    return (first < wanted) == (first < last) ? high : low;
  double under = first - wanted, over = last - wanted, at = low;
  for (int i = 0; i < 22; ++i) {
    at = high - over * (high - low) / (over - under);
    const double off = value(at) - wanted;
    if (fmath::fabs(off) < 0.001)
      break;
    if ((off < 0) == (over < 0)) {
      high = at;
      over = off;
      under /= 2;
    } else {
      low = at;
      under = off;
      over /= 2;
    }
  }
  return at;
}
// How far the treble knob is turned where it gives the most: the circuit gives less again when
// its resistance goes on down. It depends on the rate alone.
inline double most_treble_at(double rate) noexcept {
  const levels at(rate, treble_hz(rate));
  double low = 0, high = 1;
  for (int i = 0; i < 24; ++i) {
    const double one = low + (high - low) / 3, two = high - (high - low) / 3;
    if (at.treble_db(knob_at(one)) < at.treble_db(knob_at(two)))
      low = one;
    else
      high = two;
  }
  return (low + high) / 2;
}
// The knobs for so many decibels, by turns: each as if the other one stood still.
inline controls knobs_for(double rate, double most_treble, double bass_db,
                          double treble_db) noexcept {
  const levels low(rate, bass_hz), high(rate, treble_hz(rate));
  double bass = 0.5, treble = 0.5;
  // Each knob moves the other's pitch by a tenth of its own change, so three rounds are enough.
  for (int i = 0; i < 3; ++i) {
    treble = where(treble_db - high.bass_db(knob_at(bass)), most_treble, 1,
                   [&](double turned) { return high.treble_db(knob_at(turned)); });
    bass = where(bass_db - low.treble_db(knob_at(treble)), 0, 1,
                 [&](double turned) { return low.bass_db(knob_at(turned)); });
  }
  return {knob_at(bass), knob_at(treble)};
}
} // namespace detail

// The least and the most that a knob gives, in decibels.
struct knob_range {
  double least, most;
};
// The same for both knobs of an `enhancer`.
struct knob_ranges {
  knob_range bass_db, treble_db;
};
// What the knobs give at this sample rate, for a program that draws them: each with the other
// one in its middle, which changes the ends by a decibel at most. `invalid_rate` as `prepare`.
inline std::expected<knob_ranges, error> range(double rate) noexcept {
  if (const auto made = prepare(rate); !made)
    return std::unexpected(made.error());
  const auto bass = [&](double knob) { return detail::over_middle(rate, {.bass = knob}, bass_hz); };
  const auto treble = [&](double knob) {
    return detail::over_middle(rate, {.treble = knob}, treble_hz(rate));
  };
  return knob_ranges{{bass(0), bass(1)},
                     {treble(1), treble(detail::knob_at(detail::most_treble_at(rate)))}};
}

// The two resistances of `prepare` that give so many decibels at 60 Hz and in the treble
// (`treble_hz`), against 1000 Hz, to a hundredth of a decibel. What is out of reach gives the
// knob's stop. `invalid_rate` as `prepare`, and `invalid_control` for what is no number.
inline std::expected<controls, error> knobs_for(double rate, double bass_db,
                                                double treble_db) noexcept {
  if (bass_db != bass_db || treble_db != treble_db)
    return std::unexpected(error::invalid_control);
  if (const auto made = prepare(rate); !made)
    return std::unexpected(made.error());
  return detail::knobs_for(rate, detail::most_treble_at(rate), bass_db, treble_db);
}

namespace detail {
// `most_treble` is `most_treble_at(rate)`; the rate is one that `prepare` takes, and the
// knobs are numbers.
inline std::array<signal_filter::section_coefficients, 4>
filters_for(double rate, double most_treble, const enhancer& how) noexcept {
  auto made = *prepare(rate, knobs_for(rate, most_treble, how.bass_db, how.treble_db));
  const double middle = filter_design::response_db(
      std::span<const signal_filter::section_coefficients>(made), rate, middle_hz);
  const double up = audio::decibels(-middle).factor();
  for (double* one : {&made[0].b0, &made[0].b1, &made[0].b2})
    *one *= up;
  return made;
}
} // namespace detail

// The four filters of an `enhancer`, for a cascade of the program's own (audio-process): as
// `prepare` gives them for the knobs, and raised so that 1000 Hz stays as loud as it was.
// `hold` is not in them. `invalid_rate` as `prepare`, and `invalid_control` for a knob that is
// no number.
inline std::expected<std::array<signal_filter::section_coefficients, 4>, error>
filters_for(double rate, const enhancer& how) noexcept {
  if (how.bass_db != how.bass_db || how.treble_db != how.treble_db)
    return std::unexpected(error::invalid_control);
  if (const auto made = prepare(rate); !made)
    return std::unexpected(made.error());
  return detail::filters_for(rate, detail::most_treble_at(rate), how);
}

namespace detail {
// What runs in a chain; the calls are those of `audio::described`.
template <unsigned Room>
class running_enhancer {
public:
  std::expected<void, audio::error> start(const enhancer& how, double rate,
                                          unsigned channels) noexcept {
    if (!prepare(rate))
      return std::unexpected(audio::error::rate);
    if (!numbers(how))
      return std::unexpected(audio::error::setting);
    rate_ = rate;
    most_treble_ = most_treble_at(rate);
    asked_ = how;
    filters_.start(design(how), rate, channels);
    holds_ = how.hold;
    return bass_.start(band(how.hold), rate, channels);
  }
  std::expected<void, audio::error> change(const enhancer& how) noexcept {
    if (how == asked_)
      return {};
    if (!numbers(how))
      return std::unexpected(audio::error::setting);
    if (how.bass_db != asked_.bass_db || how.treble_db != asked_.treble_db)
      filters_.change(design(how));
    asked_ = how;
    holds_ = holds_ || how.hold;
    return bass_.change(band(how.hold));
  }
  void process(std::span<double> frames) noexcept {
    filters_.process(frames);
    if (holds_)
      bass_.process(frames);
  }
  void settle() noexcept {
    filters_.settle();
    if (holds_)
      bass_.settle();
  }
  // How far `hold` turns the bass down now, 0 or less.
  [[nodiscard]] audio::decibels turned() const noexcept {
    return holds_ ? bass_.turned() : audio::decibels(0);
  }

private:
  using filters = std::array<signal_filter::section_coefficients, 4>;

  static bool numbers(const enhancer& how) noexcept {
    return how.bass_db == how.bass_db && how.treble_db == how.treble_db;
  }
  // A band with a ratio of 1 turns nothing down.
  static audio::held_band band(bool hold) noexcept {
    auto made = held_bass();
    if (!hold)
      made.how.ratio = 1;
    return made;
  }
  [[nodiscard]] filters design(const enhancer& how) const noexcept {
    return filters_for(rate_, most_treble_, how);
  }

  enhancer asked_{}; // the last setting that was taken
  double rate_ = 48000;
  double most_treble_ = 0; // `most_treble_at(rate_)`
  bool holds_ = false;     // the band runs; it goes on when `hold` is taken back, with a ratio of 1
  audio::changing_sections<Room, 4> filters_;
  audio::held_band::running<Room> bass_;
};
} // namespace detail
} // namespace vtr::contour
