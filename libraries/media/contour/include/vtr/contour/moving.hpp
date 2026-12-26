// Contour whose bass knob moves by itself with each blow of the bass (decision 0263):
//
//   chain sound{stereo(48000), contour::moving{.bass = 0.8, .movement = 0.5}};
//
// `movement` is a third knob, from -1 to 1. Above 0 a blow starts where `bass` stands and gets
// deeper as it rings; below 0 the blow itself is deepest, and it closes up to `bass` after it.
// At 0 the sound is that of `enhancer`, bit for bit. 1000 Hz stays as loud as it was throughout.
//
// How much more there is at the deepest place, in decibels, and the `room` that it needs:
//
//   bass         0.6     0.8     1
//   at 30 Hz     +8.2    +5.2    +2.5
//   at 50 Hz     +5.7    +3.1    +1.3
//   room, at 1   17.6    18.5    18.5      (8.6, 12.0 and 14.9 without movement)
//   room, at -1  18.6    19.5    19.5
//
// One filter more runs before the three of `enhancer`, for the whole of the sound: what the
// bass circuit gives at the place that the knob has now, over what it gives at rest. The loudest
// channel says how loud the bass is, and all channels get the same filter, so nothing wanders
// from one ear to the other.
#pragma once
#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <expected>
#include <span>
#include <vtr/audio/error.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/contour/model.hpp>
#include <vtr/filter_design/named.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/signal_envelope/envelope.hpp>
#include <vtr/signal_filter/section.hpp>

namespace vtr::contour {
namespace detail {
template <unsigned Room>
class running_moving;
} // namespace detail

// The effect, for a chain; its rates and the stops of its knobs are those of `enhancer`.
struct moving {
  double bass = 0.6;
  double treble = 0;
  double movement = 0; // from -1, as it hits, to 1, as it rings

  friend constexpr bool operator==(const moving&, const moving&) = default;
  [[nodiscard]] constexpr const char* name() const noexcept { return "moving contour"; }
  // For the text of a refusal.
  [[nodiscard]] static constexpr const char* rates() noexcept { return enhancer::rates(); }
  template <unsigned Room>
  using running = detail::running_moving<Room>;
};

namespace detail::circuit {
// The farthest that the bass knob moves by itself, in turns, and the deepest place it gets to:
// beyond the stop at 1, where the circuit goes on, but has little more to give.
inline constexpr double most_movement = 0.7, deepest = 1.5;
// What a steady tone gets at most above the curve while the knob closes up: 0.74 dB was the most
// in a sweep of tones from 8 to 160 Hz, however softly begun, for 13 places of the bass knob.
inline constexpr double closing_db = 1;

// Where the knob rests, and how much deeper it gets at most. For a bass below `plain_below` it
// gets less, until for 0 there is nothing to move.
struct travel {
  double rest, reach;
};
inline travel travel_of(const moving& how) noexcept {
  const double rest = std::max(how.bass, plain_below);
  return {rest, std::min(most_movement, deepest - rest) * fmath::fabs(how.movement) *
                    std::min(1.0, how.bass / plain_below)};
}
// The part of the bass circuit that the knob moves is s^2 over this. For all places the pairs of
// the first two numbers lie on one straight line, and so do the feedback coefficients of the
// filters for them at a sample rate: that is why a filter may go from any to any other, however
// fast, and never grows (the test "however the knob moves ..." has the proof's numbers).
inline polynomial under_at(double place) noexcept {
  const double rb = r10 + one_step * fmath::exp(3.4657359027997265 * place);
  const double second = r7 * c5 * c1 * (rb + r1) + rb * c5 * r1 * c1;
  return {1 / second, (r7 * c5 + c1 * (rb + r1) + rb * c5) / second, 1};
}
// What `from_to` needs of a sample rate: half the time of a sample, and where 1000 Hz is, squared.
struct timing {
  double half, middle2;
};
inline timing timing_of(double rate) noexcept {
  const double middle = radians(middle_hz, rate);
  return {0.5 / rate, middle * middle};
}
// The filter that makes of the sound at one place that at another. 1000 Hz stays as loud.
inline signal_filter::section_coefficients from_to(const polynomial& rest, const polynomial& now,
                                                   const timing& at) noexcept {
  const auto [half, middle2] = at;
  const double rest0 = half * half * rest[0], now0 = half * half * now[0];
  const double under = 1 / (1 + half * now[1] + now0);
  if (rest == now) // to the last bit, so that no rounding adds up in it
    return {1, under * 2 * (now0 - 1), under * (1 - half * now[1] + now0), under * 2 * (now0 - 1),
            under * (1 - half * now[1] + now0)};
  const double over = under * fmath::sqrt(power(now, middle2) / power(rest, middle2));
  return {over * (1 + half * rest[1] + rest0), over * 2 * (rest0 - 1),
          over * (1 - half * rest[1] + rest0), under * 2 * (now0 - 1),
          under * (1 - half * now[1] + now0)};
}
constexpr moving at_the_stops(const moving& how) noexcept {
  const auto [bass, treble] = at_the_stops(controls{how.bass, how.treble});
  return {bass, treble, std::clamp(how.movement, -1.0, 1.0)};
}
constexpr bool numbers(const moving& how) noexcept {
  return how.bass == how.bass && how.treble == how.treble && how.movement == how.movement;
}
} // namespace detail::circuit

// How much louder than before the loudest pitch comes out where the knob is deepest, in
// decibels, 0 or more: what `room(enhancer)` is for a knob at rest, with what it says of music
// and of sounds made for the purpose. While the knob closes up after a blow, a steady tone can
// be a little above the curve of either end: that is in it, for a movement below 0. A knob that
// is no number gives 0. It takes a `moving` by name only: `room({.bass = 1})` stays the
// enhancer's.
inline audio::decibels room(const std::same_as<moving> auto& how) noexcept {
  namespace circuit = detail::circuit;
  if (!circuit::numbers(how))
    return audio::decibels(0);
  const moving set = circuit::at_the_stops(how);
  const auto still = circuit::make({set.bass, set.treble}, 0);
  if (!still)
    return audio::decibels(0);
  const auto [place, reach] = circuit::travel_of(set);
  const auto rest = circuit::under_at(place), deep = circuit::under_at(place + reach);
  const auto more = [&](double w2) { return circuit::power(rest, w2) / circuit::power(deep, w2); };
  const double middle = circuit::radians(circuit::middle_hz, 0), middle2 = middle * middle;
  const double before = still->power_at(middle2), less = more(middle2);
  double most = before;
  // Every hill is far wider than a step of 2 %.
  for (double hz = 5; hz < 20000; hz *= 1.02) {
    const double pitch = circuit::radians(hz, 0), w2 = pitch * pitch;
    most = std::max(most, still->power_at(w2) * std::max(1.0, more(w2) / less));
  }
  const double closing = circuit::closing_db * std::max(0.0, -set.movement) *
                         std::min(1.0, set.bass / circuit::plain_below);
  return audio::decibels(audio::decibels::of(fmath::sqrt(most / before)).value + closing);
}
// The same for `movement` as far as it goes either way, wherever it stands. Turned down by this,
// the voices stay as loud as they are while somebody turns that knob.
inline audio::decibels room_for_any_movement(moving how) noexcept {
  if (how.movement == how.movement)
    how.movement = -1; // that way needs the most
  return room(how);
}

// The curve while the knob is at `place` (`movement_filter::place`), for a program that draws it:
// this filter comes to the three of `prepare` with the same bass. A place that the knob does not
// get to is taken for the nearest one. Errors: as `prepare`.
inline std::expected<signal_filter::section_coefficients, error> moved_to(double place, double bass,
                                                                          double rate) noexcept {
  if (!fmath::isfinite(rate) || rate < 10000 || rate > 192000)
    return std::unexpected(error::invalid_rate);
  if (place != place || bass != bass)
    return std::unexpected(error::invalid_control);
  namespace circuit = detail::circuit;
  const double rest = circuit::travel_of(circuit::at_the_stops(moving{.bass = bass})).rest;
  return circuit::from_to(circuit::under_at(rest),
                          circuit::under_at(std::clamp(place, rest, circuit::deepest)),
                          circuit::timing_of(rate));
}
// The deepest place that the knob gets to with these settings, for `moved_to`. A knob that is no
// number gives 0.
inline double deepest_place(const moving& how) noexcept {
  namespace circuit = detail::circuit;
  if (!circuit::numbers(how))
    return 0;
  const auto [rest, reach] = circuit::travel_of(circuit::at_the_stops(how));
  return rest + reach;
}

// The filter that moves, alone: for a sound that then goes through the filters of `prepare` with
// the same bass, as in a cascade of `audio-process`. `moving` has it inside. No call allocates,
// throws or takes a lock, and the pieces that a sound comes in make no difference.
template <unsigned Room>
class movement_filter {
public:
  // Once, before the rest. Errors: `invalid_rate`, `invalid_control` for a knob that is no
  // number, as `prepare` has them. `channels` is from 1 to `Room`.
  std::expected<void, error> start(const moving& how, double rate, unsigned channels) noexcept {
    if (!fmath::isfinite(rate) || rate < 10000 || rate > 192000)
      return std::unexpected(error::invalid_rate);
    if (!detail::circuit::numbers(how))
      return std::unexpected(error::invalid_control);
    rate_ = rate;
    channels_ = channels;
    step_frames_ = std::max(1u, static_cast<unsigned>(rate / steps_a_second));
    const auto deep = filter_design::low_pass(rate, {.hz = ear_below_hz});
    const double half = fmath::pi * (ear_middle_hz / rate);
    const double turn = fmath::sin(half) / fmath::cos(half);
    const auto up = signal_envelope::smoothing::prepare(rate, needle_rises),
               down = signal_envelope::smoothing::prepare(rate, needle_falls);
    if (!deep || !up || !down)
      return std::unexpected(error::unrepresentable);
    ear_ = *deep;
    up_ = up->step();
    down_ = down->step();
    turn_ = (turn - 1) / (turn + 1);
    timing_ = detail::circuit::timing_of(rate);
    const auto part = [&](double seconds) {
      return -fmath::expm1(-static_cast<double>(step_frames_) / (rate * seconds));
    };
    parts_ = {.glide = part(glide),
              .loudest = part(loudest_fades),
              .before = part(before_fades),
              .presence = part(presence)};
    set(how);
    wake();
    return {};
  }
  // From the next frame on, without a click. On an error the old setting goes on.
  std::expected<void, error> change(const moving& how) noexcept {
    if (!detail::circuit::numbers(how))
      return std::unexpected(error::invalid_control);
    set(how);
    if (!runs_)
      wake();
    return {};
  }
  // Whole frames, finite, changed in place. Without a movement they stay as they are.
  void process(std::span<double> frames) noexcept {
    if (!runs_) {
      for (std::size_t at = 0; at < frames.size(); at += channels_)
        for (unsigned channel = 0; channel < channels_; ++channel)
          remember(channel, frames[at + channel], frames[at + channel]);
      return;
    }
    for (; !frames.empty(); frames = frames.subspan(channels_))
      one(frames.first(channels_));
  }
  // After every 64th frame of the sound: what is nearly nothing becomes 0, since a processor is
  // slow with the smallest numbers. A filter that has come to rest stops.
  void settle() noexcept {
    double off = 0;
    if (level_ < 1e-60)
      level_ = 0;
    for (unsigned channel = 0; channel < channels_; ++channel) {
      auto& was = heard_[channel];
      for (double* each : {&was.deep.z1, &was.deep.z2, &was.turned, &was.kept.y1, &was.kept.y2})
        if (fmath::fabs(*each) < 1e-60)
          *each = 0;
      off = std::max(
          {off, fmath::fabs(was.kept.y1 - was.kept.x1), fmath::fabs(was.kept.y2 - was.kept.x2)});
    }
    if (reach_ == 0 && deeper_[0] == 0 && deeper_[1] == 0 && from_ == rest_ && off < 1e-8)
      runs_ = false;
  }
  // Where the bass knob is just now, for a display: `bass` or deeper, up to 1.5, and never less
  // than 0.2, below which there is less of the boost, but it does not get shallower.
  [[nodiscard]] double place() const noexcept { return from_ + deeper_[1]; }

private:
  // The bass is what lies below the first; its size is measured best around the second.
  static constexpr double ear_below_hz = 120, ear_middle_hz = 45;
  // How often the knob is moved. From one time to the next the filter glides in each frame.
  static constexpr double steps_a_second = 8000;
  // What the movement is made of, in seconds: how fast the level of the bass goes up and down, how
  // long the knob needs for a turn, and how fast the memory for the loudest and for the level just
  // before fade.
  static constexpr double needle_rises = 0.006, needle_falls = 0.04, glide = 0.005,
                          loudest_fades = 2.5, before_fades = 0.05, presence = 0.025;

  struct memory {
    signal_filter::section_state deep;
    double turned = 0;
    signal_filter::section_history kept;
  };
  // The part of the way that each of them goes from one move to the next.
  struct parts {
    double glide = 1, loudest = 1, before = 1, presence = 1;
  };

  void set(const moving& how) noexcept {
    const auto [rest, reach] = detail::circuit::travel_of(detail::circuit::at_the_stops(how));
    rest_ = rest;
    reach_ = reach;
    rings_ = how.movement > 0;
  }
  // Begins to listen, from silence.
  void wake() noexcept {
    runs_ = reach_ > 0;
    deeper_ = {0, 0};
    from_ = rest_;
    under_ = detail::circuit::under_at(rest_);
    filter_ = next_ = detail::circuit::from_to(under_, under_, timing_);
    step_ = {0, 0, 0, 0, 0};
    for (auto& each : heard_) {
      each.deep = {};
      each.turned = 0;
    }
    level_ = loudest_ = there_ = 0;
    before_db_ = -80;
    since_ = 1;
    left_ = step_frames_;
  }
  void remember(unsigned channel, double in, double out) noexcept {
    signal_filter::record(heard_[channel].kept, in, out);
  }
  // How large the bass of one channel is just now, squared: its square and that of the same a
  // quarter turn later, which has none of the swinging that a size alone would have.
  double size2(memory& was, double sample) const noexcept {
    const auto deep = signal_filter::evaluate(ear_, was.deep, sample);
    was.deep = deep.next;
    const double turned = turn_ * deep.output + was.turned;
    was.turned = deep.output - turn_ * turned;
    return deep.output * deep.output + turned * turned;
  }
  void one(std::span<double> frame) noexcept {
    double most2 = 0;
    for (unsigned channel = 0; channel < channels_; ++channel)
      most2 = std::max(most2, size2(heard_[channel], frame[channel]));
    const double most = fmath::sqrt(most2);
    level_ += (most >= level_ ? up_ : down_) * (most - level_);
    if (--left_ == 0) {
      left_ = step_frames_;
      move();
    }
    filter_.b0 += step_.b0;
    filter_.b1 += step_.b1;
    filter_.b2 += step_.b2;
    filter_.a1 += step_.a1;
    filter_.a2 += step_.a2;
    for (unsigned channel = 0; channel < channels_; ++channel) {
      // From the last inputs and outputs, not from sums that hold old coefficients: what
      // changes is then only how the sound bends, and nothing of it is heard as a click.
      const auto& kept = heard_[channel].kept;
      const double in = frame[channel];
      const double out = filter_.b0 * in + filter_.b1 * kept.x1 + filter_.b2 * kept.x2 -
                         filter_.a1 * kept.y1 - filter_.a2 * kept.y2;
      remember(channel, in, out);
      frame[channel] = out;
    }
  }
  static double decibels(double size) noexcept { return 8.685889638065036553 * fmath::log(size); }
  // From 0 to 1 while `seconds` go from `begin` on, without a corner at either end.
  static double course(double seconds, double begin, double lasts) noexcept {
    const double done = std::clamp((seconds - begin) / lasts, 0.0, 1.0);
    return done * done * (3 - 2 * done);
  }
  // Moves the knob to where it should be now, and lets the filter follow until the next time.
  void move() noexcept {
    const double frames = step_frames_;
    loudest_ = level_ > loudest_ ? level_ : loudest_ + parts_.loudest * (level_ - loudest_);
    // Bass below -62 dB moves the knob less, and from -74 dB down it is the noise of a quiet
    // place.
    const double now_db = decibels(level_ + 1e-4), below = now_db - decibels(loudest_ + 0.003);
    since_ = std::min(1.0, since_ + frames / rate_);
    // A blow: 2 dB louder than just before, near the loudest of late, and not the same one.
    if (now_db - before_db_ > 2 && below > -14 && since_ > 0.15)
      since_ = 0;
    before_db_ += parts_.before * (now_db - before_db_);
    there_ += parts_.presence * (std::clamp((below + 24) / 10, 0.0, 1.0) - there_);
    const double how_far = rings_ ? course(since_, 0.03, 0.3) : 1 - course(since_, 0.05, 0.2);
    approach(deeper_[0], reach_ * there_ * how_far, parts_.glide);
    approach(deeper_[1], deeper_[0], parts_.glide);
    if (from_ != rest_) { // the bass knob itself was turned
      approach(from_, rest_, parts_.glide);
      under_ = detail::circuit::under_at(from_);
    }
    filter_ = next_;
    next_ = detail::circuit::from_to(under_, detail::circuit::under_at(place()), timing_);
    const double each = 1 / frames;
    step_ = {(next_.b0 - filter_.b0) * each, (next_.b1 - filter_.b1) * each,
             (next_.b2 - filter_.b2) * each, (next_.a1 - filter_.a1) * each,
             (next_.a2 - filter_.a2) * each};
  }
  // A part of the way, and the last billionth at once.
  static void approach(double& now, double wanted, double part) noexcept {
    now = fmath::fabs(wanted - now) < 1e-9 ? wanted : now + part * (wanted - now);
  }

  double rate_ = 48000;
  unsigned channels_ = 1;
  bool runs_ = false, rings_ = true;
  unsigned step_frames_ = 6, left_ = 6; // frames between two moves, and until the next one
  double rest_ = 0.2, reach_ = 0;
  double turn_ = 0; // of the filter that turns by a quarter
  detail::circuit::timing timing_{};
  parts parts_;
  signal_filter::section_coefficients ear_;
  double up_ = 1, down_ = 1;             // the part of the way for each sample, of
  double level_ = 0;                     // how loud the bass is just now,
  double loudest_ = 0, before_db_ = -80; // of late, and just before
  double since_ = 1;                     // seconds since the last blow
  double there_ = 0;                     // 1 while there is bass
  std::array<double, 2> deeper_{};       // than `from_`; the second is heard
  double from_ = 0.2;                    // where it rests, on the way to `rest_`
  detail::circuit::polynomial under_{};  // of `from_`
  signal_filter::section_coefficients filter_, next_, step_{0, 0, 0, 0, 0};
  std::array<memory, Room> heard_{};
};

namespace detail {
// What runs in a chain; the calls are those of `audio::described`.
template <unsigned Room>
class running_moving {
public:
  std::expected<void, audio::error> start(const moving& how, double rate,
                                          unsigned channels) noexcept {
    if (const auto done = moves_.start(how, rate, channels); !done)
      return std::unexpected(done.error() == error::invalid_rate ? audio::error::rate
                                                                 : audio::error::setting);
    asked_ = how;
    return still_.start({how.bass, how.treble}, rate, channels);
  }
  std::expected<void, audio::error> change(const moving& how) noexcept {
    if (how == asked_)
      return {};
    if (!circuit::numbers(how))
      return std::unexpected(audio::error::setting);
    // Another bass is heard only after a while, when its filters have settled. Until then the
    // knob goes back to where it rests: a way that begins at one bass is too long from another.
    waits_ = waits_ || how.bass != asked_.bass;
    asked_ = how;
    (void)moves_.change(waits_ ? moving{.bass = how.bass} : how);
    return still_.change({how.bass, how.treble});
  }
  void process(std::span<double> frames) noexcept {
    moves_.process(frames);
    still_.process(frames);
  }
  void settle() noexcept {
    moves_.settle();
    still_.settle();
    if (waits_ && !still_.changing()) {
      waits_ = false;
      (void)moves_.change(asked_);
    }
  }
  // As that of `movement_filter`; from a chain, `sound.running<contour::moving>().place()`.
  [[nodiscard]] double place() const noexcept { return moves_.place(); }

private:
  moving asked_{};     // the last setting that was taken
  bool waits_ = false; // the movement, for the filters of another bass
  movement_filter<Room> moves_;
  running_enhancer<Room> still_;
};
} // namespace detail
} // namespace vtr::contour
