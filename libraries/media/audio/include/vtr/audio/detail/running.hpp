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
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/audio/effects.hpp>
#include <vtr/audio/error.hpp>
#include <vtr/audio/sections.hpp>
#include <vtr/filter_design/named.hpp>
#include <vtr/signal_filter/section.hpp>

namespace vtr::audio::detail {
inline constexpr double most_rate = 1e7; // samples a second; error.hpp says the number
inline constexpr std::size_t most_effects = 32;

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

template <unsigned Room, std::size_t Sections>
class running_filter {
public:
  std::expected<void, error> start(const filter<Sections>& how, double rate,
                                   unsigned channels) noexcept {
    const auto made = design(how, rate);
    if (!made)
      return std::unexpected(made.error());
    rate_ = rate;
    asked_ = how;
    runs_.start(*made, rate, channels);
    return {};
  }
  std::expected<void, error> change(const filter<Sections>& how) noexcept {
    if (how == asked_)
      return {};
    const auto made = design(how, rate_);
    if (!made)
      return std::unexpected(made.error());
    asked_ = how;
    runs_.change(*made);
    return {};
  }
  void process(std::span<double> frames) noexcept { runs_.process(frames); }
  void settle() noexcept { runs_.settle(); }

private:
  double rate_ = 1;
  filter<Sections> asked_{}; // the last setting that was taken
  changing_sections<Room, Sections> runs_;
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

// A setting of a compressor, as numbers for each frame.
struct compressor_curve {
  double threshold = 0, slope = 0, half = 0, makeup = 0; // decibels, and `half` of the knee
  double attack = 1, release = 1;                        // the part of the way for each frame

  compressor_curve() = default;
  compressor_curve(const compressor& how, double rate) noexcept
      : threshold(how.threshold.value), slope(1 - 1 / how.ratio), half(how.knee.value / 2),
        makeup(how.makeup.value), attack(step(how.attack, rate)), release(step(how.release, rate)) {
  }
  static bool good(const compressor& how) noexcept {
    const auto time = [](duration t) { return t.seconds >= 0 && t.seconds <= 60; };
    return fmath::fabs(how.threshold.value) <= 120 && how.ratio >= 1 && how.knee.value >= 0 &&
           how.knee.value <= 120 && fmath::fabs(how.makeup.value) <= 120 && time(how.attack) &&
           time(how.release);
  }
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
// A duck's: the compressor's, which nothing turns further than `most`.
struct duck_curve : compressor_curve {
  double most = 0;

  duck_curve() = default;
  duck_curve(const duck& how, double rate) noexcept
      : compressor_curve(like(how), rate), most(how.by.value) {}
  // Every 10 dB of the other sound above the threshold count as 9: 12 dB are reached some 13
  // above it.
  static compressor like(const duck& how) noexcept {
    return {.threshold = how.threshold, .ratio = 10, .attack = how.attack, .release = how.release};
  }
  static bool good(const duck& how) noexcept {
    return compressor_curve::good(like(how)) && how.by.value >= 0 && how.by.value <= 120;
  }
  [[nodiscard]] double cut(double level_db) const noexcept {
    return std::min(compressor_curve::cut(level_db), most);
  }
};

// A gain for all channels that follows a level: that of the sound itself for a compressor, and
// for a duck that of the sound beside it.
template <class How, class Curve>
class running_level {
public:
  std::expected<void, error> start(const How& how, double rate, unsigned channels) noexcept {
    rate_ = rate;
    channels_ = channels;
    hold_ = static_cast<std::uint32_t>(std::max(1.0, rate / 80));
    if (!Curve::good(how))
      return std::unexpected(error::setting);
    asked_ = how;
    heard_ = Curve(how, rate);
    factor_ = decibels(heard_.makeup).factor();
    return {};
  }
  std::expected<void, error> change(const How& how) noexcept {
    if (how == asked_)
      return {};
    if (!Curve::good(how))
      return std::unexpected(error::setting);
    asked_ = how;
    if (left_ == 0)
      begin();
    else
      waiting_ = true;
    return {};
  }
  void process(std::span<double> frames) noexcept
    requires std::same_as<How, compressor>
  {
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
  // `beside` has the loudest sample of the other sound in each frame.
  void process(std::span<double> frames, std::span<const double> beside) noexcept
    requires std::same_as<How, duck>
  {
    for (std::size_t n = 0; n < beside.size(); ++n) {
      const double by = next(beside[n]);
      for (double& sample : frames.subspan(n * channels_, channels_))
        sample *= by;
    }
  }
  void settle() noexcept {}

private:
  void begin() noexcept {
    before_change_ = heard_;
    heard_ = Curve(asked_, rate_);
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

  How asked_{}; // the last setting that was taken
  double rate_ = 1;
  Curve heard_, before_change_; // while `left_` is not 0, the way from the second to the first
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
