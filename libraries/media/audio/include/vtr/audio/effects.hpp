// The effects, as a musician says them (decision 0247 item 12):
//
//   high_pass(80_Hz)   notch(50_Hz, 10)   high_shelf(8_kHz, 2_dB)   gain(-3_dB)
//   compressor{.threshold = -24_dB, .ratio = 4, .attack = 5ms}
//
// Each is a description: a few numbers and no memory of any sound, to be kept in a table
// or compared. `chain` (chain.hpp) makes what runs. Nothing is checked here, since only the
// chain knows the sample rate.
#pragma once
#include <cstddef>
#include <vtr/audio_sample/layout.hpp>
#include <vtr/audio_sample/units.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::audio {
using audio_sample::decibels, audio_sample::duration, audio_sample::form, audio_sample::hertz;
using audio_sample::layout, audio_sample::lufs, audio_sample::mono, audio_sample::stereo;
namespace literals = audio_sample::literals;

namespace detail {
template <unsigned Room, std::size_t Sections>
class running_filter;
class running_gain;
template <class How, class Curve>
class running_level;
struct compressor_curve;
struct duck_curve;
} // namespace detail

// What a filter does to the pitches around its own.
enum class shape : unsigned char {
  low_pass,
  high_pass,
  band_pass,
  notch,
  peak,
  low_shelf,
  high_shelf
};

// A filter of `Sections` steps, each of 12 dB for an octave. All shapes of one step are one
// type, so a table can hold a low shelf beside a band-pass. More steps are for `low_pass`
// and `high_pass` only.
template <std::size_t Sections = 1>
struct filter {
  shape kind = shape::peak;
  hertz at{1000}; // above 0, and below half of the sample rate
  // How narrow it is, above 0 and up to 1000. Not used with more steps than one.
  double q = fmath::sqrt(0.5);
  decibels by{0}; // for `peak` and the shelves, 120 dB at most either way

  friend constexpr bool operator==(const filter&, const filter&) = default;
  [[nodiscard]] constexpr const char* name() const noexcept {
    switch (kind) {
    case shape::low_pass:
      return "low-pass";
    case shape::high_pass:
      return "high-pass";
    case shape::band_pass:
      return "band-pass";
    case shape::notch:
      return "notch";
    case shape::peak:
      return "peak";
    case shape::low_shelf:
      return "low shelf";
    case shape::high_shelf:
      return "high shelf";
    }
    return "filter";
  }
  template <unsigned Room>
  using running = detail::running_filter<Room, Sections>; // for `chain` only
};

// Keeps what is below the pitch, and `high_pass` what is above it: 3 dB less at the pitch,
// and beyond it 6 dB for each octave and order. `Order` is even, from 2 to 16.
template <unsigned Order = 2>
  requires(Order >= 2 && Order <= 16 && Order % 2 == 0)
constexpr filter<Order / 2> low_pass(hertz at) noexcept {
  return {.kind = shape::low_pass, .at = at};
}
template <unsigned Order = 2>
  requires(Order >= 2 && Order <= 16 && Order % 2 == 0)
constexpr filter<Order / 2> high_pass(hertz at) noexcept {
  return {.kind = shape::high_pass, .at = at};
}
// `sharpness` is what engineers call q: the larger it is, the narrower the filter.
//
// Keeps the pitch as loud as it is, and less of all else: 3 dB less at a width of `at /
// sharpness`.
constexpr filter<> band_pass(hertz at, double sharpness = 1) noexcept {
  return {.kind = shape::band_pass, .at = at, .q = sharpness};
}
// Takes the pitch away and keeps the rest. A sharper one takes less with it, and needs
// longer until the pitch is gone.
constexpr filter<> notch(hertz at, double sharpness = 5) noexcept {
  return {.kind = shape::notch, .at = at, .q = sharpness};
}
// Turns the pitch and what is around it up, or down.
constexpr filter<> peak(hertz at, decibels by, double sharpness = 0.7) noexcept {
  return {.kind = shape::peak, .at = at, .q = sharpness, .by = by};
}
// Turns all that is below the pitch up or down, or all that is above it. At the pitch it is
// half of the way.
constexpr filter<> low_shelf(hertz at, decibels by, double sharpness = 0.7) noexcept {
  return {.kind = shape::low_shelf, .at = at, .q = sharpness, .by = by};
}
constexpr filter<> high_shelf(hertz at, decibels by, double sharpness = 0.7) noexcept {
  return {.kind = shape::high_shelf, .at = at, .q = sharpness, .by = by};
}

// Louder or quieter: at most 120 dB up; minus infinity is silence.
struct gain {
  decibels by{0};

  constexpr explicit gain(decibels change) noexcept : by(change) {}
  friend constexpr bool operator==(const gain&, const gain&) = default;
  [[nodiscard]] static constexpr const char* name() noexcept { return "gain"; }
  template <unsigned Room>
  using running = detail::running_gain; // for `chain` only
};

// Makes what is loud quieter, so that the rest can be louder: of each decibel above the
// threshold, one in `ratio` stays.
//
// The level is the peak of the loudest channel, a sine that touches full scale being 0 dB,
// and all channels get the same gain, so what comes from the left stays there. The gain
// goes back up when the sound has been quieter for 12.5 to 25 ms, so that it does not follow
// each wave of a bass (from 40 Hz up).
struct compressor {
  decibels threshold{-24}; // within 120 dB of 0
  double ratio = 3;        // 1 or more; 1 does nothing
  decibels knee{6};        // how gently it begins, around the threshold: 0 to 120
  decibels makeup{0};      // what everything gets on top, within 120 dB
  // The times to 63 % of the way, down and up again; 0 is at once, a minute the most.
  duration attack{0.01}, release{0.1};

  friend constexpr bool operator==(const compressor&, const compressor&) = default;
  [[nodiscard]] static constexpr const char* name() noexcept { return "compressor"; }
  template <unsigned Room>
  using running = detail::running_level<compressor, detail::compressor_curve>; // for `chain`
};

// Turns the sound down while another one is heard: music that makes room for a voice. The chain
// is given both, and changes only the first:
//
//   chain music{stereo(48000), duck{.by = 12_dB}};
//   music.process(block, voice);
//
// The level of the other sound is taken as a compressor takes its own, so a voice is still
// heard between two of its words, and the music comes back at the pace of `release`.
struct duck {
  decibels by{12};         // how much less, 0 to 120, once the other sound is 1.1 times this
                           // above the threshold
  decibels threshold{-40}; // what is quieter is no voice; within 120 dB of 0
  // The times to 63 % of the way, down and up again; 0 is at once, a minute the most.
  duration attack{0.05}, release{0.4};

  friend constexpr bool operator==(const duck&, const duck&) = default;
  [[nodiscard]] static constexpr const char* name() noexcept { return "duck"; }
  template <unsigned Room>
  using running = detail::running_level<duck, detail::duck_curve>; // for `chain` only
};
} // namespace vtr::audio
