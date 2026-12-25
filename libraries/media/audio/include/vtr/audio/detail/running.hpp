// What runs in a chain for each effect of the library. Each class has the same calls, and
// chain.hpp is their only caller:
//
//   start(how, rate, channels)  once, before the rest; an error leaves nothing to run
//   change(how)                 from the next frame; on an error the old one goes on
//   process(frames)             1 to 64 whole frames, finite, changed in place
//   settle()                    after every 64th frame of the sound
//
// `rate` is from 1 to `most_rate`, and `channels` from 1 to the room. All times are counted
// in frames, so the pieces a sound comes in make no difference. Each effect makes a sample
// at most some 10^8 times larger, so a chain of `most_effects` cannot leave `double`.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/audio/effects.hpp>
#include <vtr/audio/error.hpp>
#include <vtr/filter_design/named.hpp>
#include <vtr/signal_filter/section.hpp>

namespace vtr::audio::detail {
inline constexpr double most_rate = 1e7; // samples a second; error.hpp says the number
inline constexpr std::size_t most_effects = 32;
inline constexpr double glide_seconds = 0.02; // from one setting to the next
// A changed filter runs unheard for so many of its slowest time constants, and no longer
// than so many seconds: then it is within a thousandth of one that always ran (the test
// "a changed filter is within a thousandth ..." holds it).
inline constexpr double unheard_times = 7, most_unheard_seconds = 10;
inline constexpr double nothing = 1e-60; // far below any `float`, and above slow numbers

inline std::uint32_t glide_frames(double rate) noexcept {
  return static_cast<std::uint32_t>(std::max(1.0, rate * glide_seconds));
}

// A number on its way to another, in even steps.
class glide {
public:
  explicit constexpr glide(double value) noexcept : now_(value), to_(value) {}
  // From where it is now to `value`. Aiming at the same again changes nothing.
  void aim(double value, std::uint32_t frames) noexcept {
    if (value == to_)
      return;
    to_ = value;
    step_ = (value - now_) / frames;
    left_ = frames;
  }
  // One frame on.
  double next() noexcept {
    if (left_ > 0)
      now_ = --left_ == 0 ? to_ : now_ + step_;
    return now_;
  }
  [[nodiscard]] bool moving() const noexcept { return left_ > 0; }
  [[nodiscard]] double now() const noexcept { return now_; }

private:
  double now_, to_;
  double step_ = 0;
  std::uint32_t left_ = 0; // frames until it is there
};

template <std::size_t Sections>
using sections = std::array<signal_filter::section_coefficients, Sections>;

template <std::size_t Sections>
std::expected<sections<Sections>, error> design(const filter<Sections>& how, double rate) noexcept {
  namespace fd = filter_design;
  if (!(how.at.value > 0 && how.q > 0 && how.q <= 1000 && fmath::fabs(how.by.value) <= 120))
    return std::unexpected(error::setting);
  if (!(how.at.value < rate / 2))
    return std::unexpected(error::pitch);
  if constexpr (Sections > 1) {
    if (how.kind != shape::low_pass && how.kind != shape::high_pass)
      return std::unexpected(error::setting);
    const auto made = how.kind == shape::low_pass
                          ? fd::butterworth_low_pass<2 * Sections>(rate, how.at.value)
                          : fd::butterworth_high_pass<2 * Sections>(rate, how.at.value);
    if (!made)
      return std::unexpected(error::setting);
    return *made;
  } else {
    const auto made = [&] {
      const fd::cut cut{.hz = how.at.value, .q = how.q};
      const fd::boost boost{.hz = how.at.value, .q = how.q, .db = how.by.value};
      switch (how.kind) {
      case shape::low_pass:
        return fd::low_pass(rate, cut);
      case shape::high_pass:
        return fd::high_pass(rate, cut);
      case shape::band_pass:
        return fd::band_pass(rate, cut);
      case shape::notch:
        return fd::notch(rate, cut);
      case shape::peak:
        return fd::peaking(rate, boost);
      case shape::low_shelf:
        return fd::low_shelf(rate, boost);
      case shape::high_shelf:
        return fd::high_shelf(rate, boost);
      }
      return std::expected<fd::section, fd::error>(std::unexpected(fd::error::invalid_parameter));
    }();
    if (!made)
      return std::unexpected(error::setting);
    return sections<1>{*made};
  }
}

// How many samples the slowest part of a filter takes to fall to 1/e.
template <std::size_t Sections>
double slowest(const sections<Sections>& filter) noexcept {
  double radius = 0; // of the pole that is farthest out
  for (const auto& one : filter) {
    const double under = one.a1 * one.a1 - 4 * one.a2;
    radius = std::max(radius, under < 0 ? fmath::sqrt(one.a2)
                                        : (fmath::fabs(one.a1) + fmath::sqrt(under)) / 2);
  }
  if (radius >= 1) // so near to it that rounding says 1, as with a q of 1e-9
    return fmath::inf;
  return radius > 0 ? -1 / fmath::log(radius) : 0;
}

template <unsigned Room, std::size_t Sections>
class running_filter {
public:
  std::expected<void, error> start(const filter<Sections>& how, double rate,
                                   unsigned channels) noexcept {
    const auto made = design(how, rate);
    if (!made)
      return std::unexpected(made.error());
    rate_ = rate;
    channels_ = channels;
    asked_ = how;
    heard_.how = *made;
    return {};
  }

  std::expected<void, error> change(const filter<Sections>& how) noexcept {
    if (how == asked_)
      return {};
    const auto made = design(how, rate_);
    if (!made)
      return std::unexpected(made.error());
    asked_ = how;
    if (left_ == 0) {
      begin(*made);
    } else {
      waiting_ = !(*made == coming_.how);
      wish_ = *made;
    }
    return {};
  }

  void process(std::span<double> frames) noexcept {
    while (!frames.empty() && left_ > 0) {
      change_frame(frames.first(channels_));
      frames = frames.subspan(channels_);
    }
    if (!frames.empty())
      heard_.run(frames, channels_);
  }

  void settle() noexcept {
    heard_.settle();
    if (left_ > 0)
      coming_.settle();
  }

private:
  // A filter and what it remembers of each channel.
  struct bank {
    sections<Sections> how{};
    std::array<std::array<signal_filter::section_state, Room>, Sections> kept{};

    double one(double sample, unsigned channel) noexcept {
      for (std::size_t i = 0; i < Sections; ++i) {
        const auto done = signal_filter::evaluate(how[i], kept[i][channel], sample);
        kept[i][channel] = done.next;
        sample = done.output;
      }
      return sample;
    }
    void run(std::span<double> frames, unsigned channels) noexcept {
      for (std::size_t i = 0; i < Sections; ++i)
        for (unsigned channel = 0; channel < channels; ++channel) {
          const auto section = how[i];
          auto state = kept[i][channel];
          for (std::size_t at = channel; at < frames.size(); at += channels) {
            const auto done = signal_filter::evaluate(section, state, frames[at]);
            state = done.next;
            frames[at] = done.output;
          }
          kept[i][channel] = state;
        }
    }
    void settle() noexcept {
      for (auto& section : kept)
        for (auto& state : section) {
          state.z1 = fmath::fabs(state.z1) < nothing ? 0 : state.z1;
          state.z2 = fmath::fabs(state.z2) < nothing ? 0 : state.z2;
        }
    }
  };

  void begin(const sections<Sections>& next) noexcept {
    coming_ = {.how = next};
    const double unheard = std::min(unheard_times * slowest(next), most_unheard_seconds * rate_);
    fade_ = glide_frames(rate_);
    left_ = static_cast<std::uint32_t>(unheard) + 1 + fade_;
  }

  // One frame while two filters run: only the old one is heard, then less and less of it.
  void change_frame(std::span<double> frame) noexcept {
    --left_;
    const double part =
        left_ < fade_ ? 1 - static_cast<double>(left_) / static_cast<double>(fade_) : 0;
    for (unsigned channel = 0; channel < channels_; ++channel) {
      const double old = heard_.one(frame[channel], channel);
      const double next = coming_.one(frame[channel], channel);
      frame[channel] = left_ == 0 ? next : old + part * (next - old);
    }
    if (left_ > 0)
      return;
    heard_ = coming_;
    if (waiting_) {
      waiting_ = false;
      begin(wish_);
    }
  }

  double rate_ = 0;
  unsigned channels_ = 1;
  bool waiting_ = false;     // `wish_` is to be begun when the change is over
  std::uint32_t left_ = 0;   // frames of the change, unheard and faded; 0 is no change
  std::uint32_t fade_ = 1;   // frames of it that are faded, the last ones
  filter<Sections> asked_{}; // the last setting that was taken
  bank heard_, coming_;
  sections<Sections> wish_{};
};

class running_gain {
public:
  std::expected<void, error> start(const gain& how, double rate, unsigned channels) noexcept {
    if (!good(how))
      return std::unexpected(error::setting);
    asked_ = how;
    factor_ = glide(how.by.factor());
    frames_ = glide_frames(rate);
    channels_ = channels;
    return {};
  }
  std::expected<void, error> change(const gain& how) noexcept {
    if (how == asked_)
      return {};
    if (!good(how))
      return std::unexpected(error::setting);
    asked_ = how;
    factor_.aim(how.by.factor(), frames_);
    return {};
  }
  void process(std::span<double> frames) noexcept {
    for (; !frames.empty() && factor_.moving(); frames = frames.subspan(channels_)) {
      const double by = factor_.next();
      for (double& sample : frames.first(channels_))
        sample *= by;
    }
    const double by = factor_.now();
    for (double& sample : frames)
      sample *= by;
  }
  void settle() noexcept {}

private:
  static bool good(const gain& how) noexcept { return how.by.value <= 120; } // not for a NaN
  gain asked_{decibels(0)}; // the last setting that was taken
  glide factor_{1};
  std::uint32_t frames_ = 1; // of a glide
  unsigned channels_ = 1;
};

class running_compressor {
public:
  std::expected<void, error> start(const compressor& how, double rate, unsigned channels) noexcept {
    rate_ = rate;
    channels_ = channels;
    hold_ = static_cast<std::uint32_t>(std::max(1.0, rate / 80));
    if (!good(how))
      return std::unexpected(error::setting);
    asked_ = how;
    heard_ = curve(how, rate);
    factor_ = how.makeup.factor();
    return {};
  }
  std::expected<void, error> change(const compressor& how) noexcept {
    if (how == asked_)
      return {};
    if (!good(how))
      return std::unexpected(error::setting);
    asked_ = how;
    if (left_ == 0)
      begin();
    else
      waiting_ = true;
    return {};
  }
  void process(std::span<double> frames) noexcept {
    for (; !frames.empty(); frames = frames.subspan(channels_)) {
      const auto frame = frames.first(channels_);
      double peak = 0;
      for (const double sample : frame)
        peak = std::max(peak, fmath::fabs(sample));
      const double by = next(peak);
      for (double& sample : frame)
        sample *= by;
    }
  }
  void settle() noexcept {}

private:
  static bool good(const compressor& how) noexcept {
    const auto time = [](duration t) { return t.seconds >= 0 && t.seconds <= 60; };
    return fmath::fabs(how.threshold.value) <= 120 && how.ratio >= 1 && how.knee.value >= 0 &&
           how.knee.value <= 120 && fmath::fabs(how.makeup.value) <= 120 && time(how.attack) &&
           time(how.release);
  }

  // A setting, as numbers for each frame.
  struct curve {
    double threshold = 0, slope = 0, half = 0, makeup = 0; // decibels, and `half` of the knee
    double attack = 1, release = 1;                        // the part of the way for each frame

    curve() = default;
    curve(const compressor& how, double rate) noexcept
        : threshold(how.threshold.value), slope(1 - 1 / how.ratio), half(how.knee.value / 2),
          makeup(how.makeup.value), attack(step(how.attack, rate)),
          release(step(how.release, rate)) {}
    static double step(duration time, double rate) noexcept {
      return time.seconds > 0 ? -fmath::expm1(-1 / (time.seconds * rate)) : 1;
    }
    // The reduction in decibels for a level: 0 below the knee, a line above it, and in the
    // knee the parabola that joins them (the formula of gain-curve's compression.hpp, for a
    // level that may be minus infinity).
    [[nodiscard]] double cut(double level_db) const noexcept {
      const double over = level_db - threshold;
      if (!(over > -half))
        return 0;
      if (over >= half)
        return slope * over;
      return slope * (over + half) * (over + half) / (4 * half);
    }
  };

  void begin() noexcept {
    before_change_ = heard_;
    heard_ = curve(asked_, rate_);
    fade_ = left_ = glide_frames(rate_);
  }

  // The gain of the next frame, whose loudest sample is `peak`.
  double next(double peak) noexcept {
    // The loudest of the last one to two spans of 12.5 ms: a sine from 40 Hz up has one
    // peak in each, so that its level stands still.
    now_ = std::max(now_, peak);
    const double level = std::max(before_, now_);
    if (++count_ >= hold_) {
      before_ = now_;
      now_ = 0;
      count_ = 0;
    }
    if (level != level_) {
      level_ = level;
      level_db_ = decibels::of(level).value;
    }
    // While a setting changes, what the two curves say is mixed, and not their numbers: a
    // threshold and a ratio that are both half way can cut more than either setting does.
    double wanted = heard_.cut(level_db_), makeup = heard_.makeup;
    const bool changes = left_ > 0;
    if (changes) {
      const double old = static_cast<double>(--left_) / static_cast<double>(fade_);
      wanted += old * (before_change_.cut(level_db_) - wanted);
      makeup += old * (before_change_.makeup - makeup);
    }
    if (wanted != cut_ || changes) {
      cut_ += (wanted > cut_ ? heard_.attack : heard_.release) * (wanted - cut_);
      if (fmath::fabs(wanted - cut_) < 1e-9) // decibels
        cut_ = wanted;
      factor_ = decibels(makeup - cut_).factor();
    }
    if (left_ == 0 && std::exchange(waiting_, false))
      begin();
    return factor_;
  }

  compressor asked_{}; // the last setting that was taken
  double rate_ = 1;
  curve heard_, before_change_; // while `left_` is not 0, the way from the second to the first
  double now_ = 0, before_ = 0; // the peaks of this span and of the last one
  double level_ = 0;            // the larger one, and the same in decibels
  double level_db_ = -fmath::inf;
  double cut_ = 0;                     // the reduction now, in decibels
  double factor_ = 1;                  // of makeup and cut
  std::uint32_t hold_ = 1, count_ = 0; // frames of a span, and how many are over
  std::uint32_t fade_ = 1, left_ = 0;  // frames of a change, and how many are to come
  unsigned channels_ = 1;
  bool waiting_ = false; // `asked_` is to be begun when the change is over
};
} // namespace vtr::audio::detail
