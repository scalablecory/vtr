// An ordinary boost, to compare Contour with: a peak that stands at 60 Hz whatever it gives, the
// plain filter of any equalizer. It is as strong as Contour is at 60 Hz, has Contour's own treble,
// so that the two differ in the bass alone, and leaves 1000 Hz as loud as it was.
//
// An ordinary bass knob, a low shelf, would be another choice: it has no top, and gives the very
// bottom as much as it gives 60 Hz.
//
// No allocation, nothing thrown.
#pragma once
#include "knobs.hpp"
#include <algorithm>
#include <array>
#include <vtr/audio/effects.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>

namespace wav_app {
inline constexpr double bass_hz = 60, middle_hz = 1000;

class ordinary {
public:
  // One that gives `bass_hz` so many decibels, 20 either way at most, at a rate that Contour takes
  // and with a `treble` that is a number.
  static ordinary of(double rate, double bass_db, double treble) noexcept {
    const auto high = vtr::contour::prepare(rate, {.bass = 0, .treble = treble});
    VTR_ASSERT(high); // see above
    ordinary made(rate, treble, *high);
    // The middle and the treble reach 60 Hz a little, so it takes some rounds. What is off shrinks
    // to less than half in each.
    for (int i = 0; i < 24; ++i) {
      made.peak_db_ += bass_db - made.db(bass_hz);
      made.design();
    }
    return made;
  }
  // What it gives a pitch, in decibels.
  [[nodiscard]] double db(double hz) const noexcept { return raw(hz) - middle_; }
  // What makes the middle as loud as it was, after the filters: decibels, and as a factor.
  [[nodiscard]] double level_db() const noexcept { return -middle_; }
  [[nodiscard]] double level() const noexcept { return vtr::audio::decibels(-middle_).factor(); }
  // The filters for one that runs its own.
  [[nodiscard]] std::array<vtr::signal_filter::section_coefficients, 4> sections() const noexcept {
    return {high_[0], high_[1], high_[2], low_};
  }
  // The same for a chain: `treble`, then `peak`.
  [[nodiscard]] vtr::contour::enhancer treble() const noexcept {
    return {.bass = 0, .treble = treble_};
  }
  [[nodiscard]] vtr::audio::filter<> peak() const noexcept {
    return vtr::audio::peak(vtr::audio::hertz(bass_hz), vtr::audio::decibels(peak_db_), peak_q);
  }

private:
  using section = vtr::signal_filter::section_coefficients;
  static constexpr double peak_q = 0.7; // as wide as `audio::peak` is

  ordinary(double rate, double treble, const std::array<section, 3>& high) noexcept
      : rate_(rate), treble_(treble), high_(high) {
    design();
  }
  void design() noexcept {
    const auto low =
        vtr::filter_design::peaking(rate_, {.hz = bass_hz, .q = peak_q, .db = peak_db_});
    VTR_ASSERT(low); // the pitch is far below half of the rate
    low_ = *low;
    middle_ = raw(middle_hz);
  }
  [[nodiscard]] double raw(double hz) const noexcept {
    return vtr::filter_design::response_db(low_, rate_, hz) +
           vtr::filter_design::response_db(high_, rate_, hz);
  }

  double rate_, treble_, peak_db_ = 0;
  double middle_ = 0; // what the filters give 1000 Hz, in decibels
  section low_{};
  std::array<section, 3> high_; // Contour with its bass at 0
};
} // namespace wav_app
