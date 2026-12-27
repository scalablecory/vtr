// What runs in a chain for `with_room` (room.hpp): the level in front, the effect, and for a way
// that listens what it heard. The calls are those of detail/running.hpp.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/room.hpp>

namespace vtr::audio::detail {
// How far the sound is turned down, on its way from one place to another, as a factor.
class turned_down {
public:
  void start(double to, double rate) noexcept {
    now_ = to_ = wanted_ = to;
    rate_ = rate;
  }
  // For a knob of the effect. First down, by a little more than either setting needs, and up when
  // the effect's filters have settled: a full-scale tone was up to 1.45 dB over it while
  // Contour's bass got deeper, for up to 0.42 seconds after the turn. The start is from the
  // settings, not from where a turn before this one has just got to: many small turns go no lower
  // than a large one.
  void turn(double to) noexcept {
    if (to == wanted_)
      return;
    const double low = std::min(now_, std::min(wanted_, to) * a_little_more);
    wanted_ = to;
    aim(low, frames(down_seconds));
    waits_ = frames(rest_seconds);
  }
  // Straight there, for what is no turn of a knob of the effect.
  void go(double to, std::uint32_t count) noexcept {
    wanted_ = to;
    aim(to, count);
  }
  [[nodiscard]] std::uint32_t frames(double seconds) const noexcept {
    return static_cast<std::uint32_t>(std::max(1.0, rate_ * seconds));
  }
  // Also right after a knob was turned and turned back, since the effect goes there and back.
  [[nodiscard]] bool moving() const noexcept { return now_ != wanted_ || left_ > 0; }
  [[nodiscard]] double now() const noexcept { return now_; }

  void process(std::span<double> frames, unsigned channels) noexcept {
    for (; !frames.empty() && moving(); frames = frames.subspan(channels)) {
      one_on();
      for (double& sample : frames.first(channels))
        sample *= now_;
    }
    for (double& sample : frames)
      sample *= now_;
  }

  static constexpr double up_seconds = 0.2;

private:
  static constexpr double a_little_more = 0.83, down_seconds = 0.01, rest_seconds = 0.5;

  void aim(double to, std::uint32_t count) noexcept {
    to_ = to;
    left_ = count;
    step_ = (to - now_) / left_;
  }
  // First down, then the wait, then up to what is wanted.
  void one_on() noexcept {
    if (left_ > 0) {
      now_ = --left_ == 0 ? to_ : now_ + step_;
    } else if (--waits_ == 0) {
      aim(wanted_, frames(up_seconds));
    }
  }

  double now_ = 1, wanted_ = 1; // where the gain is, and where it goes in the end
  double to_ = 1, step_ = 0;    // where it goes first
  double rate_ = 1;
  std::uint32_t left_ = 0, waits_ = 1; // frames until it is at `to_`, and then until it goes on
};

// How much a sound needed, and how much the effect could have needed with the knobs of then, in
// decibels.
struct need {
  double most = -1000; // nothing was heard; also below 0, for a quiet sound
  double of = 0;
  // With the knobs of now. What the effect can need more is added, and what it can need less is
  // not taken off: a song needs a smaller part of that than all.
  [[nodiscard]] double with(double full) const noexcept {
    return std::min(most + std::max(0.0, full - of), full);
  }
};

// What a sound needed in the last hour: the highest of each ten minutes in which something was
// heard, pauses left out.
class last_hour {
public:
  void start(double rate, std::optional<decibels> kept, double full) noexcept {
    pieces_ = static_cast<std::uint32_t>(std::max(10.0, 600 * rate / piece_frames));
    known_ = kept && kept->value >= 0 && kept->value <= 120;
    if (known_)
      needs_[0] = {.most = kept->value, .of = full};
    turn(full);
  }
  // A piece needed so much, as a size.
  void hear(double size) noexcept {
    if (++heard_ == pieces_) {
      heard_ = 0;
      at_ = static_cast<std::uint8_t>((at_ + 1) % needs_.size());
      needs_[at_] = {};
      highest_ = 0;
    }
    known_ = known_ || heard_ == pieces_ / 10;
    if (size > highest_) {
      highest_ = size;
      needs_[at_] = {.most = decibels::of(size).value, .of = full_};
    }
  }
  // The effect can need `full` now.
  void turn(double full) noexcept {
    full_ = full;
    highest_ = decibels(needs_[at_].with(full)).factor();
  }
  [[nodiscard]] std::optional<decibels> needed() const noexcept {
    if (!known_)
      return std::nullopt;
    double most = 0;
    for (const need& each : needs_)
      most = std::max(most, each.with(full_));
    return decibels(most);
  }

private:
  std::array<need, 6> needs_{};
  double highest_ = 0; // of these ten minutes, as a size and with the knobs of now
  double full_ = 0;
  std::uint32_t pieces_ = 10, heard_ = 0; // of 64 frames: in ten minutes, and in these so far
  std::uint8_t at_ = 0;
  bool known_ = false; // a minute was heard, or it was told
};

// What only a way that listens needs. Decibels, but for sizes; a piece is 64 frames.
struct room_heard {
  last_hour hour;
  std::optional<need> before;  // what the hour needed when the way began
  double peak = 0;             // a size: the highest sample of the piece that is heard now
  double done = 0, wanted = 0; // room that was made since the way began, and that is to be made
  double sunk = 0, less = 0;   // of `done`, by all of the sound and by the effect
  double less_size = 1;        // `less` as a size
  double told = 0;             // `less` as the effect knows it
  double seconds = 0;          // of a piece
  std::uint32_t quiet = 0, a_pause = 1; // pieces without a sound, and how many make a pause
  std::uint32_t waits = 0;              // pieces since the effect was told
};
struct nothing_heard {};

template <class Effect, class Way, unsigned Room>
class running_room {
  using held = typename Effect::template running<Room>;
  static constexpr bool listens = listens_for_room<Way>;
  static_assert(most_delay<held> == 0,
                "an effect with a delay stands beside with_room in the chain, not inside");
  static_assert(!listening<held>, "an effect that listens to another sound stands beside "
                                  "with_room in the chain, not inside");

public:
  template <class Behind>
  std::expected<void, error> start(const roomy<Effect, Way, Behind>& how, double rate,
                                   unsigned channels) noexcept {
    if (const auto done = effect_.start(how.effect, rate, channels); !done)
      return done;
    asked_ = how.effect;
    way_ = how.way;
    channels_ = channels;
    full_ = full_of(how.effect);
    if constexpr (listens) {
      heard_.seconds = piece_frames / rate;
      heard_.a_pause = static_cast<std::uint32_t>(pause_seconds / heard_.seconds) + 1;
      std::optional<decibels> kept;
      if constexpr (requires { how.way.needed; })
        kept = how.way.needed;
      heard_.hour.start(rate, kept, full_);
      begin_again(true);
    }
    place();
    level_.start(factor(), rate);
    return {};
  }
  template <class Behind>
  std::expected<void, error> change(const roomy<Effect, Way, Behind>& how) noexcept {
    const bool turned = !(how.effect == *asked_), other = !(how.way == way_);
    if (!turned && !other)
      return {};
    double keeps = 0; // how much weaker the effect stays
    if constexpr (listens)
      keeps = other ? 0 : heard_.less;
    if (turned)
      if (const auto done = tell(how.effect, keeps); !done)
        return done;
    asked_ = how.effect;
    way_ = how.way;
    full_ = full_of(how.effect);
    if constexpr (listens) {
      heard_.hour.turn(full_);
      if (other)
        begin_again(turned);
      heard_.told = keeps;
      heard_.less_size = decibels(less()).factor();
      heard_.wanted = heard_.done; // what the knobs of before still asked for
    }
    place();
    if (turned)
      level_.turn(factor());
    else
      level_.go(factor(), level_.frames(turned_down::up_seconds));
    return {};
  }
  void process(std::span<double> frames) noexcept {
    level_.process(frames, channels_);
    effect_.process(frames);
    if constexpr (listens)
      for (const double sample : frames)
        heard_.peak = std::max(heard_.peak, fmath::fabs(sample));
  }
  void settle() noexcept {
    effect_.settle();
    if constexpr (listens)
      listen(std::exchange(heard_.peak, 0));
  }

  // For the thread that plays.
  [[nodiscard]] room_left now() const noexcept {
    return {.left = decibels(room_), .needed = needed(), .less = decibels(less())};
  }
  [[nodiscard]] std::optional<decibels> needed() const noexcept {
    if constexpr (listens)
      return heard_.hour.needed();
    else
      return std::nullopt;
  }
  // What runs for the effect inside, as `chain::running` has it for one of its own.
  [[nodiscard]] const held& effect() const noexcept { return effect_; }

private:
  static constexpr double pause_seconds = 2, pause_size = 1e-3; // -60 dB
  // How often the effect is told that it is to be weaker: each time it may design filters.
  static constexpr double tell_seconds = 0.04;

  static double full_of(const Effect& how) noexcept {
    const double all = room(how).value;
    return all >= 0 ? std::min(all, 120.0) : 0; // what is no number is 0
  }
  // By how much the effect is weaker. An effect that was turned down has no more to give than all.
  [[nodiscard]] double less() const noexcept {
    if constexpr (listens)
      return std::min(heard_.less, full_);
    else
      return 0;
  }
  [[nodiscard]] double factor() const noexcept { return decibels(-room_).factor(); }
  // The room: where the way begins with the knobs of now, and what has sunk since it began.
  void place() noexcept {
    std::optional<decibels> before;
    if constexpr (listens)
      if (heard_.before)
        before = decibels(std::max(0.0, heard_.before->with(full_)));
    const double at = way_.begins(decibels(full_), before).value;
    room_ = at < 0 ? 0 : at < full_ ? at : full_; // what is no number is all
    if constexpr (listens)
      room_ = std::min(full_ - less(), room_ + heard_.sunk);
  }
  std::expected<void, error> tell(const Effect& how, double less) noexcept {
    if constexpr (listens && can_have_less<Effect>)
      if (less > 0)
        return effect_.change(with_less(how, decibels(less)));
    return effect_.change(how);
  }
  // As if nothing had gone over. `knows`: the effect was told of its whole setting already.
  void begin_again(bool knows) noexcept {
    if (heard_.told > 0 && !knows)
      (void)tell(*asked_, 0); // it had this setting before
    heard_.done = heard_.wanted = heard_.sunk = heard_.less = heard_.told = 0;
    heard_.less_size = 1;
    heard_.before.reset();
    if (const auto hour = needed())
      heard_.before = need{.most = hour->value, .of = full_};
  }
  // After each piece, whose highest sample came out as `peak`.
  void listen(double peak) noexcept {
    if (peak < pause_size * level_.now()) {
      if (heard_.quiet < heard_.a_pause && ++heard_.quiet == heard_.a_pause) {
        begin_again(false);
        place();
        level_.go(factor(), piece_frames);
      }
      return;
    }
    heard_.quiet = 0;
    if (level_.moving()) // a knob is turned, and the level is not that of the setting
      return;
    heard_.hour.hear(peak / level_.now() * heard_.less_size);
    if (peak > 1)
      heard_.wanted = std::max(heard_.wanted, heard_.done + decibels::of(peak).value);
    if (heard_.done < heard_.wanted)
      make_room(way_.when_over());
  }
  // What one piece adds to the room.
  void make_room(giving speed) noexcept {
    double rest = full_ - room_ - less(); // what both make together is the full room at most
    const double sinks = std::min(speed.sinks * heard_.seconds, rest);
    if (sinks > 0) {
      heard_.sunk += sinks;
      heard_.done += sinks;
      room_ += sinks;
      rest -= sinks;
      level_.go(factor(), piece_frames);
    }
    if constexpr (can_have_less<Effect>) {
      const double shrinks = std::min(speed.shrinks * heard_.seconds, rest);
      if (shrinks > 0) {
        heard_.less += shrinks;
        heard_.less_size = decibels(heard_.less).factor();
        heard_.done += shrinks;
      }
      const bool due = ++heard_.waits * heard_.seconds >= tell_seconds;
      if (heard_.less > heard_.told && (due || heard_.done >= heard_.wanted)) {
        heard_.waits = 0;
        heard_.told = heard_.less;
        (void)tell(*asked_, heard_.less);
      }
    }
  }

  held effect_;
  std::optional<Effect> asked_; // the last setting that was taken, whole; there from `start` on
  [[no_unique_address]] Way way_{};
  turned_down level_;
  double full_ = 0, room_ = 0; // decibels: what the effect can need, and what is left for it
  unsigned channels_ = 1;
  [[no_unique_address]] std::conditional_t<listens, room_heard, nothing_heard> heard_;
};
} // namespace vtr::audio::detail

namespace vtr::audio {
template <std::size_t Sections>
decibels room(const filter<Sections>& how) noexcept {
  const double by = how.by.value, q = how.q;
  if (Sections > 1 || !(q > 0 && q <= 1000 && fmath::fabs(by) <= 120))
    return decibels(0); // steep ones add nothing, and the others are refused by the chain
  switch (how.kind) {
  case shape::peak:
    return decibels(std::max(0.0, by));
  case shape::low_pass:
  case shape::high_pass:
    return q * q <= 0.5 ? decibels(0) : decibels::of(q / fmath::sqrt(1 - 0.25 / (q * q)));
  case shape::low_shelf:
  case shape::high_shelf: {
    // Of the analog filter, which the one that runs has the values of, each at another pitch. A
    // high shelf is a low one seen from the other end.
    const double a = decibels(by / 2).factor(), slope = a / (q * q);
    double most = 1;
    for (double w2 = 1e-6; w2 < 1e6; w2 *= 1.02) {
      const double over = a - w2, under = 1 - a * w2;
      most = std::max(most, a * a * (over * over + slope * w2) / (under * under + slope * w2));
    }
    return decibels(std::max({0.0, by, decibels::of(most).value / 2}));
  }
  case shape::band_pass:
  case shape::notch:
    break;
  }
  return decibels(0);
}

template <whole_sound Sound, needs_room Effect>
std::expected<decibels, refusal> needed_by(const Sound& sound, const Effect& effect) {
  const double full = room(effect).value;
  auto runs = chain_for(sound, gain(decibels(-full)), effect);
  if (!runs)
    return std::unexpected(runs.error());
  const std::span<const float> samples(sound.samples);
  const std::size_t channels = sound.form().channels;
  std::array<float, detail::piece_frames * 8> memory; // NOLINT: written before it is read
  double highest = 0;
  for (std::size_t at = 0; at + channels <= samples.size();) {
    const std::size_t frames = std::min(detail::piece_frames, (samples.size() - at) / channels);
    const auto part = std::span(memory).first(frames * channels);
    std::ranges::copy(samples.subspan(at, part.size()), part.begin());
    runs->process(part);
    for (const float sample : part)
      highest = std::max(highest, fmath::fabs(static_cast<double>(sample)));
    at += part.size();
  }
  return decibels(highest > 0 ? std::max(0.0, decibels::of(highest).value + full) : 0);
}
} // namespace vtr::audio
