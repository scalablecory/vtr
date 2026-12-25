// What a musician counts in, as types: a pitch in hertz, a level or a change of level in
// decibels, a loudness in LUFS and a time (decision 0247 item 3).
//
//   using namespace vtr::audio_sample::literals;
//   high_pass(80_Hz);  gain(-3_dB);  gain(-16_LUFS - measured);  // the last is in decibels
//
// A bare number does not become one of them, since `0.5` could be half as loud or half a
// decibel. Two loudnesses have a difference, in decibels, and no sum. A level and a change
// of level are both `decibels`, as on a mixing desk. Values are not checked here: whoever
// takes one says what it refuses.
#pragma once
#include <compare>
#include <vtr/fmath/fmath.hpp>

namespace vtr::audio_sample {
// A frequency.
struct hertz {
  double value;
  constexpr explicit hertz(double count) noexcept : value(count) {}
  friend constexpr auto operator<=>(const hertz&, const hertz&) = default;
};

// A level relative to full scale (a sample of 1 is 0 dB), or a change of level.
struct decibels {
  double value;
  constexpr explicit decibels(double count) noexcept : value(count) {}
  // The level of a sample's size: 20 log10(size), minus infinity for 0.
  static constexpr decibels of(double size) noexcept {
    return size > 0 ? decibels(fmath::log(size) * 8.685889638065036553) : decibels(-fmath::inf);
  }
  // What a sample is multiplied by: 1 for 0 dB, 0 for minus infinity.
  [[nodiscard]] constexpr double factor() const noexcept {
    return value == 0 ? 1 : fmath::exp(value * 0.11512925464970228420);
  }
  friend constexpr auto operator<=>(const decibels&, const decibels&) = default;
  friend constexpr decibels operator-(decibels a) noexcept { return decibels(-a.value); }
  friend constexpr decibels operator+(decibels a, decibels b) noexcept {
    return decibels(a.value + b.value);
  }
  friend constexpr decibels operator-(decibels a, decibels b) noexcept {
    return decibels(a.value - b.value);
  }
};

// A loudness as ITU-R BS.1770 measures it. One step is one decibel.
struct lufs {
  double value;
  constexpr explicit lufs(double count) noexcept : value(count) {}
  friend constexpr auto operator<=>(const lufs&, const lufs&) = default;
  friend constexpr lufs operator-(lufs a) noexcept { return lufs(-a.value); }
  friend constexpr decibels operator-(lufs a, lufs b) noexcept {
    return decibels(a.value - b.value);
  }
  friend constexpr lufs operator+(lufs a, decibels b) noexcept { return lufs(a.value + b.value); }
  friend constexpr lufs operator-(lufs a, decibels b) noexcept { return lufs(a.value - b.value); }
};

// A time: any `std::chrono` duration, or a count of seconds where there is no `<chrono>`
// (which this header leaves out, since it costs every includer two seconds).
struct duration {
  double seconds;
  constexpr explicit duration(double count) noexcept : seconds(count) {}
  template <class Chrono>
    requires requires(Chrono time) {
      time.count();
      Chrono::period::num;
      Chrono::period::den;
    }
  constexpr duration(Chrono time) noexcept
      : seconds(static_cast<double>(time.count()) * static_cast<double>(Chrono::period::num) /
                static_cast<double>(Chrono::period::den)) {}
  friend constexpr auto operator<=>(const duration&, const duration&) = default;
};

inline namespace literals {
constexpr hertz operator""_Hz(unsigned long long count) noexcept {
  return hertz(static_cast<double>(count));
}
constexpr hertz operator""_Hz(long double count) noexcept {
  return hertz(static_cast<double>(count));
}
constexpr hertz operator""_kHz(unsigned long long count) noexcept {
  return hertz(1000 * static_cast<double>(count));
}
constexpr hertz operator""_kHz(long double count) noexcept {
  return hertz(static_cast<double>(1000 * count));
}
constexpr decibels operator""_dB(unsigned long long count) noexcept {
  return decibels(static_cast<double>(count));
}
constexpr decibels operator""_dB(long double count) noexcept {
  return decibels(static_cast<double>(count));
}
constexpr lufs operator""_LUFS(unsigned long long count) noexcept {
  return lufs(static_cast<double>(count));
}
constexpr lufs operator""_LUFS(long double count) noexcept {
  return lufs(static_cast<double>(count));
}
} // namespace literals
} // namespace vtr::audio_sample
