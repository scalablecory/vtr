// A signal at another sample rate, block by block (decision 0247 items 21 and 22):
//
//   resampler<2> up(44100, 48000);             // stereo; all its memory is inside
//   const auto [taken, given] = up.process(in, out);
//   ...
//   while (const auto given = up.end(out))     // what is left when the signal has ended
//
// What it needs is known before it runs. `sizeof` is all its memory, the same for any two
// rates: 3.7 KB for each two channels. `window_seconds()` is how far it looks ahead, and
// `needed(480)` how many frames it wants for the next 480.
//
// The output has the frames whose time lies in the input, and the first of both are at the
// same time: nothing is shifted, and `length(frames)` says how many there are. A place in time
// is counted in whole numbers, so nothing drifts, and the same signal gives the same samples
// whatever blocks it comes in. Two rates that are the same give the input, bit for bit.
//
// Pitches up to 0.458 of the lower rate stay as they are. From there to half of it they get
// softer, and above that nothing is left, so nothing folds back.
//
// `process`, `end` and `needed` are for the audio thread: they allocate nothing, take no lock
// and throw nothing. An object belongs to one thread at a time.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/signal_resample/detail/filter.hpp>
#include <vtr/signal_resample/error.hpp>

namespace vtr::signal_resample {
inline constexpr double most_rate = 4'000'000, most_ratio = 256;

// Why there is no resampler for these two rates, for a program that has them from a file.
[[nodiscard]] constexpr std::optional<error> refused(double from, double to) noexcept {
  if (!(from >= 1 && from <= most_rate && to >= 1 && to <= most_rate))
    return error::rate;
  if (from > to * most_ratio || to > from * most_ratio)
    return error::ratio;
  return std::nullopt;
}

// How far a call came, in frames.
struct progress {
  std::size_t taken = 0, given = 0;
};

// Room for so many channels; a program that knows their number only when it runs says it to the
// constructor.
template <unsigned Room>
class resampler {
  static_assert(Room > 0, "a signal has at least one channel");

public:
  // Both rates in frames a second, each taken to its thousandth.
  // Throws: `invalid_argument` with the error of `refused`, or `channels` for none or more than
  // there is room for.
  resampler(double from, double to, unsigned channels = Room) : channels_(channels) {
    if (const auto no = refused(from, to))
      raise<invalid_argument>(*no);
    if (channels == 0 || channels > Room)
      raise<invalid_argument>(error::channels);
    const auto in = static_cast<std::uint64_t>(from * 1000 + 0.5),
               out = static_cast<std::uint64_t>(to * 1000 + 0.5), both = std::gcd(in, out);
    in_ = in / both;
    out_ = out / both;
    window_ = in == out ? 0 : static_cast<double>(detail::reach) / std::min(from, to);
    reset();
  }

  // Takes frames from `in` and puts frames into `out` until one of the two is used up, and
  // says how many. Both are whole frames, the channels side by side; anything else is a mistake
  // of the program, and panics. A sample that is no number is silence, and one that comes out
  // beyond `float` the largest there is; `replaced()` counts both.
  //
  // The first frame that comes after an `end` begins a new signal, and what was left of the old
  // one is dropped.
  progress process(std::span<const float> in, std::span<float> out) noexcept {
    VTR_ASSERT(in.size() % channels_ == 0 && out.size() % channels_ == 0);
    progress done;
    if (ending_) {
      if (in.empty())
        return done;
      reset();
    }
    while (!out.empty()) {
      if (ready()) {
        give(out.first(channels_));
        out = out.subspan(channels_);
        ++done.given;
      } else {
        if (in.empty())
          break;
        take(in.first(channels_));
        in = in.subspan(channels_);
        ++done.taken;
      }
    }
    return done;
  }

  // The input has ended: puts what is left into `out`, says how many frames that were, and is
  // to be called until it says 0. Then the object is as new, for another signal.
  //
  // Without room it does nothing. So a callback whose input is all in memory can always write
  //
  //   const auto step = process(left, block);
  //   const auto given = step.given + end(block.subspan(step.given * channels));
  //
  // since `process` leaves room only when its input is used up.
  std::size_t end(std::span<float> out) noexcept {
    VTR_ASSERT(out.size() % channels_ == 0);
    if (out.empty())
      return 0;
    if (!ending_) {
      ending_ = true;
      // Going down, what still sums up are the frames before the end, and none can grow.
      left_ = out_ < in_ ? detail::reach - 1 + (part_ > 0 ? 1u : 0u) : ahead();
    }
    std::size_t given = 0;
    while (!out.empty() && step_to_the_end()) {
      give(out.first(channels_));
      out = out.subspan(channels_);
      ++given;
    }
    if (given == 0)
      reset();
    return given;
  }

  // Exactly how many frames of input the next `frames` of output need, until the end of the
  // signal; for up to 2^30 of them.
  [[nodiscard]] std::uint64_t needed(std::uint64_t frames) const noexcept {
    if (frames == 0)
      return 0;
    if (out_ >= in_) // the output moves over the input
      return missing_ + advance(frames - 1, in_, out_, part_);
    // Frame number n from here on is finished by the input that reaches the place n + 1 later:
    // the least count k with part + k * out >= n * in.
    return advance_up_to(frames + skip_);
  }
  // How many frames come out of a whole signal of `frames`; 2^64 - 1 for more than that.
  [[nodiscard]] std::uint64_t length(std::uint64_t frames) const noexcept {
    const std::uint64_t whole = frames / in_, rest = frames % in_;
    const std::uint64_t last = (rest * out_ + in_ - 1) / in_;
    if (whole > (std::numeric_limits<std::uint64_t>::max() - last) / out_)
      return std::numeric_limits<std::uint64_t>::max();
    return whole * out_ + last;
  }
  // How long after a frame has come in the one of the same time can come out: 112 frames of
  // the lower rate, and 0 between two rates that are the same.
  [[nodiscard]] double window_seconds() const noexcept { return window_; }
  // Samples so far that were no numbers, or beyond `float`.
  [[nodiscard]] std::uint64_t replaced() const noexcept { return replaced_; }

  // Forgets the signal, as before the first frame. The count stays.
  void reset() noexcept {
    for (window& one : memory_)
      if (out_ >= in_)
        one.heard = {};
      else
        one.sums = {};
    at_ = 0;
    part_ = 0;
    missing_ = ahead() + 1;
    skip_ = detail::reach - 1;
    done_ = ending_ = false;
  }

private:
  // A channel's window. Going up it is the last 224 samples, each of them twice, so that they
  // lie in a row from any place. Going down it is the sums of the 224 output frames that the
  // input still adds to. Both take the same memory.
  union window {
    std::array<float, 2 * detail::taps> heard;
    std::array<double, detail::taps> sums;
  };

  [[nodiscard]] std::uint32_t ahead() const noexcept { return in_ == out_ ? 0 : detail::reach; }
  [[nodiscard]] bool ready() const noexcept { return out_ >= in_ ? missing_ == 0 : done_; }

  // How many whole places `steps` steps of `by / of` make, from `part / of` on.
  static std::uint64_t advance(std::uint64_t steps, std::uint64_t by, std::uint64_t of,
                               std::uint64_t part) noexcept {
    // `by`, `of` and `part` are below 2^32, so nothing here leaves 64 bits up to 2^30 steps.
    return steps / of * by + (steps % of * by + part) / of;
  }
  // The least number of inputs after which the place has moved by `whole`.
  [[nodiscard]] std::uint64_t advance_up_to(std::uint64_t whole) const noexcept {
    const std::uint64_t turns = whole / out_, rest = whole % out_;
    // rest * in - part <= k * out; the part is below `in`, so a `rest` of 0 needs one turn less.
    if (rest == 0)
      return turns * in_ - part_ / out_;
    return turns * in_ + (rest * in_ - part_ + out_ - 1) / out_;
  }

  void take(std::span<const float> frame) noexcept {
    std::array<float, Room> clean{};
    for (unsigned channel = 0; channel < channels_; ++channel) {
      const bool finite = fmath::isfinite(static_cast<double>(frame[channel]));
      clean[channel] = finite ? frame[channel] : 0;
      replaced_ += finite ? 0 : 1;
    }
    if (out_ >= in_) {
      for (unsigned channel = 0; channel < channels_; ++channel)
        memory_[channel].heard[at_] = memory_[channel].heard[at_ + detail::taps] = clean[channel];
      at_ = at_ + 1 == detail::taps ? 0 : at_ + 1;
      --missing_;
      return;
    }
    detail::filter_row room;
    const auto& weight =
        detail::weights(static_cast<double>(part_) / static_cast<double>(in_), room);
    const std::size_t before_the_seam = detail::taps - at_;
    for (unsigned channel = 0; channel < channels_; ++channel) {
      const auto sample = static_cast<double>(clean[channel]);
      double* const sums = memory_[channel].sums.data();
      for (std::size_t i = 0; i < before_the_seam; ++i)
        sums[at_ + i] += sample * static_cast<double>(weight[i]);
      for (std::size_t i = before_the_seam; i < detail::taps; ++i)
        sums[i - before_the_seam] += sample * static_cast<double>(weight[i]);
    }
    part_ += out_;
    if (part_ >= in_) {
      part_ -= in_;
      finish();
    }
  }
  // Going down: nothing is added any more to the oldest sum. Those before the first frame of
  // the output are dropped.
  void finish() noexcept {
    if (skip_ == 0) {
      done_ = true;
      return;
    }
    --skip_;
    drop();
  }
  void drop() noexcept {
    for (unsigned channel = 0; channel < channels_; ++channel)
      memory_[channel].sums[at_] = 0;
    at_ = at_ + 1 == detail::taps ? 0 : at_ + 1;
  }

  void give(std::span<float> frame) noexcept {
    if (out_ < in_) {
      const double scale = static_cast<double>(out_) / static_cast<double>(in_);
      for (unsigned channel = 0; channel < channels_; ++channel)
        frame[channel] = sample(memory_[channel].sums[at_] * scale);
      drop();
      done_ = false;
      return;
    }
    if (in_ == out_) {
      for (unsigned channel = 0; channel < channels_; ++channel)
        frame[channel] = memory_[channel].heard[at_ + detail::taps - 1];
      missing_ = 1;
      return;
    }
    detail::filter_row room;
    const auto& weight =
        detail::weights(static_cast<double>(part_) / static_cast<double>(out_), room);
    for (unsigned channel = 0; channel < channels_; ++channel) {
      const float* const heard = memory_[channel].heard.data() + at_;
      std::array<double, 16> sums{}; // side by side, so that a processor can add many at once
      for (std::size_t i = 0; i < detail::taps; i += sums.size())
        for (std::size_t lane = 0; lane < sums.size(); ++lane)
          sums[lane] +=
              static_cast<double>(weight[i + lane]) * static_cast<double>(heard[i + lane]);
      double all = 0;
      for (const double sum : sums)
        all += sum;
      frame[channel] = sample(all);
    }
    part_ += in_;
    if (part_ >= out_) {
      part_ -= out_;
      missing_ = 1;
    }
  }
  float sample(double value) noexcept {
    constexpr double most = std::numeric_limits<float>::max();
    if (value >= -most && value <= most)
      return static_cast<float>(value);
    ++replaced_;
    return static_cast<float>(value < 0 ? -most : most);
  }

  // Makes the next frame ready after the last input, if it still lies in the signal.
  bool step_to_the_end() noexcept {
    if (out_ < in_) {
      while (left_ > 0) {
        --left_;
        finish();
        if (done_)
          return true;
      }
      return false;
    }
    // Silence comes after the signal, and moves its last frame up to the middle of the window.
    const std::array<float, Room> silence{};
    for (; missing_ > 0; --left_) {
      if (left_ == 0)
        return false;
      take(std::span(silence).first(channels_));
    }
    return true;
  }

  std::uint64_t in_ = 1, out_ = 1; // the two rates, without what they have in common
  std::uint64_t part_ = 0;         // the place between two frames of the lower rate, of the higher
  std::uint64_t replaced_ = 0;
  double window_ = 0;
  unsigned channels_;
  std::uint32_t at_ = 0;      // the oldest of the 224
  std::uint32_t missing_ = 0; // going up: how many frames the next output still waits for
  std::uint32_t skip_ = 0;    // going down: how many sums lie before the first output
  std::uint32_t left_ = 0;    // after the end: how many frames of silence, or sums, still come
  bool done_ = false;         // going down: the oldest sum is finished; never between two calls
  bool ending_ = false;
  std::array<window, Room> memory_;
};
} // namespace vtr::signal_resample
