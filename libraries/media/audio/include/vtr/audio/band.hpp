// One band of the sound held back when it gets loud, and only it (decision 0247 item 19): the
// note that a room makes boom, the hiss of an "s".
//
//   chain room{stereo(48000), hold_back(73_Hz, {.q = 1.5, .threshold = -24_dB, .ratio = 10})};
//
// It is the band of `audio-dynamics` with its controller, as an effect. All channels are
// turned alike, by what they have in the band together. Where nothing is too loud, the sound
// goes through as it was, bit for bit.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/audio/effects.hpp>
#include <vtr/audio/error.hpp>
#include <vtr/audio/sections.hpp>
#include <vtr/audio_dynamics/prepare.hpp>

namespace vtr::audio {
namespace detail {
template <unsigned Room>
class running_band;
} // namespace detail

// How a band is held back.
struct holding {
  double q = fmath::sqrt(0.5); // how narrow the band is, above 0 and up to 1000
  // From here on it is turned down, 120 dB either way at most. 0 dB is a sine in the band that
  // touches full scale, as for `compressor`; `audio-dynamics` counts the same sine as -3 dB.
  decibels threshold{-24};
  double ratio = 4;    // of so many decibels above the threshold one is left; from 1 on
  decibels knee{6};    // how wide the bend there is, 0 to 120
  decibels most{24};   // it is never turned down by more, 0 to 120
  double punch = 0.75; // how much of the first moment of a stroke is let through, 0 to 1
  duration attack{0.03}, release{0.12}; // above 0, and a minute at most
  // How long the band is loud before it counts as loud, above 0 and a minute at most. A short
  // time catches single notes and an "s"; a long one lets short strokes pass.
  duration notice{0.12};

  // Where to begin, by what is to be caught; what is given here is what `holding{}` has not.
  // The levels are for a finished mix, and first proposals: change them by ear. They are the
  // same as those of `audio_dynamics::config`.
  //
  // A bass line in which one note is louder than the rest: each note by itself, quickly.
  static constexpr holding bass_notes() noexcept {
    return {.q = 1.5,
            .threshold = decibels(-21),
            .ratio = 10,
            .most = decibels(18),
            .attack = duration(0.005),
            .release = duration(0.05),
            .notice = duration(0.03)};
  }
  // The hiss of an "s", around 6 kHz: within a few milliseconds, and nothing is let through.
  static constexpr holding hiss() noexcept {
    return {.q = 1,
            .threshold = decibels(-30),
            .most = decibels(12),
            .punch = 0,
            .attack = duration(0.002),
            .release = duration(0.04),
            .notice = duration(0.006)};
  }

  friend constexpr bool operator==(const holding&, const holding&) = default;
};

// The description of a band that is held back; `hold_back` makes one.
struct held_band {
  hertz at{120}; // the middle of the band, above 0 and below half of the sample rate
  holding how{};

  friend constexpr bool operator==(const held_band&, const held_band&) = default;
  [[nodiscard]] constexpr const char* name() const noexcept { return "held band"; }
  template <unsigned Room>
  using running = detail::running_band<Room>;
};

[[nodiscard]] constexpr held_band hold_back(hertz at, holding how = {}) noexcept {
  return {at, how};
}

// The same band for `audio-dynamics` itself, for a cascade of the program's own.
[[nodiscard]] constexpr audio_dynamics::config config_of(const held_band& band) noexcept {
  const holding& how = band.how;
  audio_dynamics::config low;
  low.amount = 1;
  low.punch_preserve = how.punch;
  // The power of a sine is 3 dB below that of its peak.
  low.curve = {.threshold_db = how.threshold.value - 3.010299956639812,
               .ratio = how.ratio,
               .knee_db = how.knee.value,
               .range_db = how.most.value};
  low.body_seconds = how.notice.seconds;
  low.fast_seconds = std::min(low.fast_seconds, how.notice.seconds / 3);
  low.engage_seconds = how.attack.seconds;
  low.recover_seconds = how.release.seconds;
  low.frequency_hz = band.at.value;
  low.q = how.q;
  return low;
}

namespace detail {
template <unsigned Room>
class running_band {
public:
  std::expected<void, error> start(const held_band& how, double rate, unsigned channels) noexcept {
    const auto made = design(how, rate);
    if (!made)
      return std::unexpected(made.error());
    rate_ = rate;
    channels_ = channels;
    asked_ = how;
    heard_.plan = made;
    return {};
  }
  // Another band runs unheard until its filter has settled, and is then faded to in 20 ms. How
  // far it turns down goes on from where it is, and finds its new place at the attack's and
  // the release's pace.
  std::expected<void, error> change(const held_band& how) noexcept {
    if (how == asked_)
      return {};
    const auto made = design(how, rate_);
    if (!made)
      return std::unexpected(made.error());
    asked_ = how;
    if (left_ == 0) {
      begin(*made);
    } else {
      waiting_ = true;
      wish_ = made;
    }
    return {};
  }
  void process(std::span<double> frames) noexcept {
    for (; !frames.empty(); frames = frames.subspan(channels_)) {
      const auto frame = frames.first(channels_);
      if (left_ == 0)
        heard_.run(frame);
      else
        change_frame(frame);
    }
  }
  void settle() noexcept {
    heard_.settle();
    if (left_ > 0)
      coming_.settle();
  }
  // How far the band is turned down after the last frame, 0 or less.
  [[nodiscard]] decibels turned() const noexcept { return decibels(heard_.control.gain_db); }

private:
  using prepared = std::expected<audio_dynamics::prepared, error>; // never an error when kept

  static prepared design(const held_band& band, double rate) noexcept {
    const auto time = [](duration t) { return t.seconds > 0 && t.seconds <= 60; };
    const auto up_to_120 = [](decibels d) { return d.value >= 0 && d.value <= 120; };
    const holding& how = band.how;
    if (!(band.at.value > 0 && how.q > 0 && how.q <= 1000 &&
          fmath::fabs(how.threshold.value) <= 120 && how.ratio >= 1 && up_to_120(how.knee) &&
          up_to_120(how.most) && how.punch >= 0 && how.punch <= 1 && time(how.attack) &&
          time(how.release) && time(how.notice)))
      return std::unexpected(error::setting);
    if (!(band.at.value < rate / 2))
      return std::unexpected(error::pitch);
    const auto made = audio_dynamics::prepare(rate, config_of(band));
    if (!made)
      return std::unexpected(error::setting);
    return *made;
  }

  // A band, what its filter remembers of each channel, and how far it is turned down.
  struct bank {
    prepared plan = std::unexpected(error::setting);
    std::array<signal_filter::section_state, Room> kept{};
    audio_dynamics::group_state control{};

    void run(std::span<double> frame) noexcept {
      std::array<double, Room> band{};
      double power = 0;
      for (std::size_t channel = 0; channel < frame.size(); ++channel) {
        const auto done =
            signal_filter::evaluate(plan->coefficients(), kept[channel], frame[channel]);
        kept[channel] = done.next;
        band[channel] = done.output;
        power += done.output * done.output;
      }
      // What other effects have made as large as this would leave `double` as a power.
      power = std::min(power / static_cast<double>(frame.size()), 1e200);
      if (const auto next = audio_dynamics::controller::evaluate(
              plan->control(), control, power, {.amount = 1, .punch_preserve = punch()}))
        control = *next;
      if (control.gain_db == 0)
        return;
      const double less = decibels(control.gain_db).factor() - 1;
      for (std::size_t channel = 0; channel < frame.size(); ++channel)
        frame[channel] += less * band[channel];
    }
    [[nodiscard]] double punch() const noexcept { return plan->settings().punch_preserve; }
    void settle() noexcept {
      for (auto& state : kept) {
        state.z1 = fmath::fabs(state.z1) < nothing ? 0 : state.z1;
        state.z2 = fmath::fabs(state.z2) < nothing ? 0 : state.z2;
      }
      for (double* value : {&control.fast.value, &control.body.value})
        *value = *value < nothing ? 0 : *value;
      for (double* db : {&control.sustain_db, &control.relief_db, &control.gain_db})
        *db = fmath::fabs(*db) < 1e-9 ? 0 : *db; // far below what a `float` can show
      control.relief_db = std::min(control.relief_db, -control.sustain_db);
    }
  };

  void begin(const audio_dynamics::prepared& next) noexcept {
    coming_ = {.plan = next, .control = heard_.control};
    const double most = next.settings().curve.range_db;
    auto& control = coming_.control; // within what the new setting can turn down
    control.sustain_db = std::max(control.sustain_db, -most);
    control.relief_db = std::min(control.relief_db, -control.sustain_db);
    control.gain_db = std::max(control.gain_db, -most);
    fade_ = glide_frames(rate_);
    left_ = unheard_frames(std::array{next.coefficients()}, rate_) + fade_;
  }
  void change_frame(std::span<double> frame) noexcept {
    std::array<double, Room> other{};
    const auto next = std::span(other).first(frame.size());
    std::ranges::copy(frame, next.begin());
    heard_.run(frame);
    coming_.run(next);
    --left_;
    const double part =
        left_ < fade_ ? 1 - static_cast<double>(left_) / static_cast<double>(fade_) : 0;
    for (std::size_t channel = 0; channel < frame.size(); ++channel)
      frame[channel] =
          left_ == 0 ? next[channel] : frame[channel] + part * (next[channel] - frame[channel]);
    if (left_ > 0)
      return;
    heard_ = coming_;
    if (waiting_) {
      waiting_ = false;
      begin(*wish_);
    }
  }

  held_band asked_{}; // the last setting that was taken
  double rate_ = 1;
  unsigned channels_ = 1;
  bool waiting_ = false;   // `wish_` is to be begun when the change is over
  std::uint32_t left_ = 0; // frames of the change, unheard and faded; 0 is no change
  std::uint32_t fade_ = 1; // frames of it that are faded, the last ones
  bank heard_, coming_;
  prepared wish_ = std::unexpected(error::setting);
};
} // namespace detail
} // namespace vtr::audio
