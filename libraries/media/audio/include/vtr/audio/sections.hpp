// Filters that run and can be changed for others without a click: the part that the filters
// of a chain share with an effect of another library that is made of filters too (its
// `running`, as chain.hpp's `described` says).
//
//   changing_sections<2, 4> filters;           // room for two channels, four sections each
//   filters.start(prepared, 48000, 2);
//   filters.process(frames);                   // in place, every channel through all four
//   filters.change(others);                    // heard when they have settled, then faded to
//
// No call allocates, throws or takes a lock.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/fmath/fmath.hpp>
#include <vtr/signal_filter/section.hpp>

namespace vtr::audio {
namespace detail {
inline constexpr double glide_seconds = 0.02; // from one setting to the next
// A changed filter runs unheard for so many of its slowest time constants, and no longer
// than so many seconds: then it is within a thousandth of one that always ran (the test
// "a changed filter is within a thousandth ..." holds it).
inline constexpr double unheard_times = 7, most_unheard_seconds = 10;
inline constexpr double nothing = 1e-60; // far below any `float`, and above slow numbers

inline std::uint32_t glide_frames(double rate) noexcept {
  return static_cast<std::uint32_t>(std::max(1.0, rate * glide_seconds));
}

// How many frames the slowest part of a filter takes to fall to 1/e.
template <std::size_t Sections>
double slowest(const std::array<signal_filter::section_coefficients, Sections>& filter) noexcept {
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
// How many frames a filter that starts from silence runs before it is heard.
template <std::size_t Sections>
std::uint32_t
unheard_frames(const std::array<signal_filter::section_coefficients, Sections>& filter,
               double rate) noexcept {
  return static_cast<std::uint32_t>(
             std::min(unheard_times * slowest(filter), most_unheard_seconds * rate)) +
         1;
}
} // namespace detail

// `Sections` filters one after the other, for up to `Room` channels. The filters are stable
// ones, and what they do to a sample stays within some 10^8 times its size.
template <unsigned Room, std::size_t Sections>
class changing_sections {
public:
  using filters = std::array<signal_filter::section_coefficients, Sections>;

  // Once, before the rest: `rate` from 1 to 10^7, `channels` from 1 to `Room`.
  void start(const filters& how, double rate, unsigned channels) noexcept {
    rate_ = rate;
    channels_ = channels;
    heard_.how = how;
  }

  // Other filters: they run unheard until they have settled, for seven of their time constants
  // and 10 s at most, and are then faded to in 20 ms. What is asked for meanwhile waits, and
  // the last one wins.
  void change(const filters& how) noexcept {
    if (left_ == 0) {
      begin(how);
    } else {
      waiting_ = !(how == coming_.how);
      wish_ = how;
    }
  }

  // Whole frames, finite, changed in place.
  void process(std::span<double> frames) noexcept {
    while (!frames.empty() && left_ > 0) {
      change_frame(frames.first(channels_));
      frames = frames.subspan(channels_);
    }
    if (!frames.empty())
      heard_.run(frames, channels_);
  }

  // After every 64th frame of the sound: what is nearly nothing becomes 0, since a processor
  // is slow with the smallest numbers.
  void settle() noexcept {
    heard_.settle();
    if (left_ > 0)
      coming_.settle();
  }

private:
  // Filters and what they remember of each channel.
  struct bank {
    filters how{};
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
          state.z1 = fmath::fabs(state.z1) < detail::nothing ? 0 : state.z1;
          state.z2 = fmath::fabs(state.z2) < detail::nothing ? 0 : state.z2;
        }
    }
  };

  void begin(const filters& next) noexcept {
    coming_ = {.how = next};
    fade_ = detail::glide_frames(rate_);
    left_ = detail::unheard_frames(next, rate_) + fade_;
  }

  // One frame while two run: only the old one is heard, then less and less of it.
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

  double rate_ = 1;
  unsigned channels_ = 1;
  bool waiting_ = false;   // `wish_` is to be begun when the change is over
  std::uint32_t left_ = 0; // frames of the change, unheard and faded; 0 is no change
  std::uint32_t fade_ = 1; // frames of it that are faded, the last ones
  bank heard_, coming_;
  filters wish_{};
};
} // namespace vtr::audio
