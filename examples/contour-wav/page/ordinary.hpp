// An ordinary boost, to compare Contour with: a peak that stands at 60 Hz whatever it gives, and a
// shelf for the treble. Both are the plain filters of any equalizer. The two are as strong as
// Contour is at 60 Hz and in the treble, and 1000 Hz stays as loud as it was.
//
// An ordinary bass knob, a low shelf, would be another choice: it has no top, and gives more than
// either at the very bottom (`shelf_db`).
//
// No allocation, nothing thrown.
#pragma once
#include <array>
#include <vtr/audio/effects.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>

namespace wav_app {
class ordinary {
public:
  // One that gives 60 Hz so many decibels and `contour::treble_hz` so many, 20 either way at
  // most, at a rate that Contour takes.
  static ordinary of(double rate, double bass_db, double treble_db) noexcept {
    ordinary made(rate);
    // Each filter reaches the other's pitch and the middle a little, so it takes some rounds.
    // What is off shrinks to less than half in each.
    for (int i = 0; i < 24; ++i) {
      const double bass = bass_db - made.db(vtr::contour::bass_hz);
      const double treble = treble_db - made.db(vtr::contour::treble_hz(rate));
      made.peak_db_ += bass;
      made.shelf_db_ += treble;
      made.design();
    }
    return made;
  }
  // What it gives a pitch, in decibels.
  [[nodiscard]] double db(double hz) const noexcept { return raw(hz) - middle_; }
  // What makes the middle as loud as it was, after the two filters: decibels, and as a factor.
  [[nodiscard]] double level_db() const noexcept { return -middle_; }
  [[nodiscard]] double level() const noexcept { return vtr::audio::decibels(-middle_).factor(); }
  // The two filters for one that runs its own.
  [[nodiscard]] std::array<vtr::signal_filter::section_coefficients, 2> sections() const noexcept {
    return {low_, high_};
  }
  // The same two filters for a chain.
  [[nodiscard]] vtr::audio::filter<> peak() const noexcept {
    return vtr::audio::peak(vtr::audio::hertz(vtr::contour::bass_hz),
                            vtr::audio::decibels(peak_db_), peak_q);
  }
  [[nodiscard]] vtr::audio::filter<> shelf() const noexcept {
    return vtr::audio::high_shelf(vtr::audio::hertz(corner()), vtr::audio::decibels(shelf_db_),
                                  shelf_q);
  }

private:
  using section = vtr::signal_filter::section_coefficients;
  static constexpr double peak_q = 0.7; // as wide as `audio::peak` is
  // With these the shelf is within a decibel of Contour's treble all the way.
  static constexpr double shelf_q = 0.5, corner_part = 0.625; // 10 kHz of 16

  explicit ordinary(double rate) noexcept : rate_(rate) { design(); }
  [[nodiscard]] double corner() const noexcept {
    return corner_part * vtr::contour::treble_hz(rate_);
  }
  void design() noexcept {
    const auto low = vtr::filter_design::peaking(
        rate_, {.hz = vtr::contour::bass_hz, .q = peak_q, .db = peak_db_});
    const auto high =
        vtr::filter_design::high_shelf(rate_, {.hz = corner(), .q = shelf_q, .db = shelf_db_});
    VTR_ASSERT(low && high); // both pitches are below half of the rate
    low_ = *low;
    high_ = *high;
    middle_ = raw(vtr::contour::middle_hz);
  }
  [[nodiscard]] double raw(double hz) const noexcept {
    return vtr::filter_design::response_db(low_, rate_, hz) +
           vtr::filter_design::response_db(high_, rate_, hz);
  }

  double rate_, peak_db_ = 0, shelf_db_ = 0;
  double middle_ = 0; // what the two give 1000 Hz, in decibels
  section low_{}, high_{};
};
} // namespace wav_app
