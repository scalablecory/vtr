// Contour as one effect with two knobs, each from 0 to 1 (decision 0260):
//
//   apply(band, contour::orange);                            // a lot of bass, in one word
//   chain sound{stereo(48000), contour::enhancer{.bass = 0.3, .treble = 0.5}};
//   sound.set(contour::red);                                 // while it plays, without a click
//   chain safe{stereo(48000), gain(-room(contour::orange)), contour::orange}; // room for it
//
// It is the three filters of model.hpp and nothing else. The bass is a hill whose top grows and
// slides deeper as its knob turns; 1000 Hz stays as loud as it was.
//
//   bass    0      0.2     0.4     0.6     0.8     1
//   top     none   +2.2    +5.1    +8.6    +12.0   +14.9 dB
//   at             68      50      38      29      23 Hz
//
// The treble is another hill, up to as high: even in decibels, its top from 7 to 17 kHz.
//
//   treble  0      0.2     0.4     0.6     0.8     1
//   top     none   +3.0    +6.0    +8.9    +11.9   +14.9 dB
//   at             8.4     10.0    11.9    14.2    17 kHz
//
// A chain's `set_strength` is another thing: it mixes the plain sound in, and the hill then gets
// lower where it stands, without sliding back up.
#pragma once
#include <algorithm>
#include <array>
#include <expected>
#include <span>
#include <vtr/audio/effects.hpp>
#include <vtr/audio/error.hpp>
#include <vtr/audio/sections.hpp>
#include <vtr/contour/model.hpp>

namespace vtr::contour {
namespace detail {
template <unsigned Room>
class running_enhancer;
}

// The effect, for a chain at 10,000 to 192,000 samples a second. A knob beyond 0 or 1 stands at
// its stop, as a real one does. One that is no number is refused.
struct enhancer {
  double bass = 0.6;
  double treble = 0; // at 0 it changes nothing

  friend constexpr bool operator==(const enhancer&, const enhancer&) = default;
  [[nodiscard]] constexpr const char* name() const noexcept { return "contour enhancer"; }
  // For the text of a refusal.
  [[nodiscard]] static constexpr const char* rates() noexcept { return "10000 to 192000"; }
  template <unsigned Room>
  using running = detail::running_enhancer<Room>;
};
// Three settings to begin with, named as the lamp of a ZO2 shows them: its steps 8, 16 and 32.
inline constexpr enhancer yellow{.bass = 0.6}, orange{.bass = 0.8}, red{.bass = 1};

// How much louder than before the loudest pitch comes out, in decibels, 0 or more: turned down
// by that much before the enhancer, no steady tone goes over full scale. Music seldom needs all
// of it, and a sound made for the purpose can need 5 dB more, or 9 with both knobs at 1. A knob
// that is no number gives 0.
inline audio::decibels room(const enhancer& how) noexcept {
  if (how.bass != how.bass || how.treble != how.treble)
    return audio::decibels(0);
  const auto analog =
      detail::circuit::make(detail::circuit::at_the_stops({how.bass, how.treble}), 0);
  if (!analog)
    return audio::decibels(0);
  const auto power = [&](double hz) {
    const double pitch = detail::circuit::radians(hz, 0);
    return analog->power_at(pitch * pitch);
  };
  // Every hill is far wider than a step of 2 %.
  double most = power(detail::circuit::middle_hz);
  const double before = most;
  for (double hz = 5; hz < 20000; hz *= 1.02)
    most = std::max(most, power(hz));
  return audio::decibels::of(fmath::sqrt(most / before));
}

namespace detail {
// What runs in a chain; the calls are those of `audio::described`, and one more.
template <unsigned Room>
class running_enhancer {
public:
  std::expected<void, audio::error> start(const enhancer& how, double rate,
                                          unsigned channels) noexcept {
    const auto made = design(how, rate);
    if (!made)
      return std::unexpected(made.error());
    rate_ = rate;
    asked_ = how;
    filters_.start(*made, rate, channels);
    return {};
  }
  std::expected<void, audio::error> change(const enhancer& how) noexcept {
    if (how == asked_)
      return {};
    const auto made = design(how, rate_);
    if (!made)
      return std::unexpected(made.error());
    asked_ = how;
    filters_.change(*made);
    return {};
  }
  void process(std::span<double> frames) noexcept { filters_.process(frames); }
  void settle() noexcept { filters_.settle(); }
  // For moving.hpp: another setting is on its way.
  [[nodiscard]] bool changing() const noexcept { return filters_.changing(); }

private:
  static std::expected<std::array<signal_filter::section_coefficients, 3>, audio::error>
  design(const enhancer& how, double rate) noexcept {
    const auto made = prepare(rate, {how.bass, how.treble});
    if (!made)
      return std::unexpected(made.error() == error::invalid_rate ? audio::error::rate
                                                                 : audio::error::setting);
    return *made;
  }

  enhancer asked_{}; // the last setting that was taken
  double rate_ = 48000;
  audio::changing_sections<Room, 3> filters_;
};
} // namespace detail
} // namespace vtr::contour
