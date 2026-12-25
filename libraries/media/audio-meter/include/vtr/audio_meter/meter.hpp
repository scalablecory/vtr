// A streaming float32 meter: per channel, the cumulative sample peak, signed DC (mean),
// RMS, sample count and count of samples above unity, from interleaved frames.
//
// The caller owns one `channel_state` per channel (`requirements`), binds it, feeds one
// frame per `process` and reads any channel at any time. Sums are Neumaier-compensated
// in binary64; values are promoted to double before squaring, so no finite float input
// can overflow before the count does. A refused frame changes no channel, and errors
// are not sticky. Sample peak is not true peak (true_peak.hpp), and RMS is not loudness
// (loudness.hpp). No allocation, no audio retained, no lookahead.
//
// `meter`, at the end, is the same in an object that holds its memory: begin with it.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <vtr/audio_meter/error.hpp> // IWYU pragma: export
#include <vtr/audio_sample/layout.hpp>
#include <vtr/audio_sample/units.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/memory.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::audio_meter {
using audio_sample::form, audio_sample::layout, audio_sample::mono, audio_sample::stereo;
// A refused frame: the error and the channel it was found on (0 when not per channel).
struct fault {
  error code;
  std::size_t channel = 0;
};
// The number of `channel_state` objects a binding needs, and their alignment.
struct storage {
  std::size_t states;
  static constexpr auto alignment = alignof(double);
};
// One channel's running totals, owned by the caller and written only by `process` and
// `reset`: the compensated sum of samples and of their squares (each a value plus its
// Neumaier correction), the largest magnitude seen, the sample count and the count of
// samples with magnitude above 1. Value-initialized is the empty state.
struct channel_state {
  double sum = 0, sum_correction = 0, squares = 0, squares_correction = 0, peak = 0;
  std::uint64_t count = 0, over_unity = 0;
  friend bool operator==(const channel_state&, const channel_state&) = default;
};
// One channel's metrics: peak magnitude, mean (signed DC), root mean square and the two
// counts; all zero before the first sample.
struct reading {
  double sample_peak = 0, dc = 0, rms = 0;
  std::uint64_t count = 0, over_unity = 0;

  // The peak and the RMS in decibels, 0 being a sample of 1, and never below -120. A sine
  // that touches full scale has an RMS of -3 dB.
  [[nodiscard]] double peak_db() const noexcept { return decibels_of(sample_peak); }
  [[nodiscard]] double rms_db() const noexcept { return decibels_of(rms); }

private:
  static double decibels_of(double size) noexcept {
    return std::max(-120.0, audio_sample::decibels::of(size).value);
  }
};
// The storage for `channels` channels: `invalid_channels` for zero, `size_overflow`
// when the state array's byte size would overflow.
inline std::expected<storage, error> requirements(std::size_t channels) noexcept {
  if (!channels)
    return std::unexpected(error::invalid_channels);
  if (channels > std::numeric_limits<std::size_t>::max() / sizeof(channel_state))
    return std::unexpected(error::size_overflow);
  return storage{channels};
}
// True when `s` is consistent with some sequence of finite float samples: every value
// finite, peak in [0, FLT_MAX], over-unity counts agreeing with the peak, the sums
// within what count samples of at most peak could give (with 1e-12 slack), and the
// empty state exactly zero. It cannot tell a forged consistent state from a real one.
inline bool valid(const channel_state& s) noexcept {
  for (double x : {s.sum, s.sum_correction, s.squares, s.squares_correction, s.peak})
    if (!fmath::isfinite(x))
      return false;
  if (s.peak < 0 || s.peak > std::numeric_limits<float>::max() || s.over_unity > s.count)
    return false;
  if (!s.count)
    return s == channel_state{};
  const double limit = static_cast<double>(s.count) * s.peak;
  const double square_limit = limit * s.peak;
  constexpr double slack = 1 + 1e-12;
  const double total = s.sum + s.sum_correction, squares = s.squares + s.squares_correction;
  if ((s.over_unity != 0 && s.peak <= 1) || (s.over_unity == 0 && s.peak > 1) ||
      squares * slack < s.peak * s.peak ||
      total * total > static_cast<double>(s.count) * squares * slack ||
      (s.count == 1 && fmath::fabs(total) != s.peak))
    return false;
  return fmath::fabs(s.sum) <= limit * slack && fmath::fabs(s.sum_correction) <= limit * slack &&
         fmath::fabs(s.sum + s.sum_correction) <= limit * slack && s.squares >= 0 &&
         s.squares <= square_limit * slack &&
         fmath::fabs(s.squares_correction) <= square_limit * slack &&
         s.squares + s.squares_correction >= 0 &&
         s.squares + s.squares_correction <= square_limit * slack;
}
// Neumaier's compensated addition: adds `x` to `sum` and the rounding error to
// `correction`; the total is sum + correction.
inline void accumulate(double x, double& sum, double& correction) noexcept {
  const double next = sum + x;
  correction += fmath::fabs(sum) >= fmath::fabs(x) ? (sum - next) + x : (x - next) + sum;
  sum = next;
}
// What a channel's totals, which are `valid`, say of it.
inline reading measured(const channel_state& totals) noexcept {
  if (totals.count == 0)
    return {};
  const double n = static_cast<double>(totals.count);
  return {totals.peak, (totals.sum + totals.sum_correction) / n,
          fmath::sqrt((totals.squares + totals.squares_correction) / n), totals.count,
          totals.over_unity};
}
// A meter borrows caller state until unbind/destruction; it never stores audio.
// Processing is one frame, all channels atomically. Errors are nonsticky.
class processor {
  // The borrowed per-channel states; empty while unbound.
  std::span<channel_state> state_{};

public:
  processor() = default;
  processor(const processor&) = delete;
  processor& operator=(const processor&) = delete;
  processor(processor&&) = delete;
  processor& operator=(processor&&) = delete;
  // One frame per call; no lookahead.
  static constexpr std::size_t input_window_frames = 1;
  std::size_t channels() const noexcept { return state_.size(); }
  // Borrows the first `channels` states of `state` and clears them. Refusals keep the
  // old binding: `requirements`' errors, `storage` for a short span, `alias` when the
  // span overlaps the processor.
  std::expected<void, error> bind(std::size_t channels, std::span<channel_state> state) noexcept {
    const auto size = requirements(channels);
    if (!size)
      return std::unexpected(size.error());
    if (state.size() < size->states)
      return std::unexpected(error::storage);
    state = state.first(channels);
    if (memory_overlaps(this, sizeof(*this), state.data(), state.size_bytes()))
      return std::unexpected(error::alias);
    state_ = state;
    reset();
    return {};
  }
  // Clears every bound channel to the empty state.
  void reset() noexcept { std::fill(state_.begin(), state_.end(), channel_state{}); }
  // Releases the states (their contents are left as they are).
  void unbind() noexcept { state_ = {}; }
  // The metrics of `channel` so far: `invalid_channels` when it is not bound (or the
  // meter is unbound), `invalid_state` when its state fails `valid`.
  std::expected<reading, error> read(std::size_t channel) const noexcept {
    if (channel >= state_.size())
      return std::unexpected(error::invalid_channels);
    const auto& s = state_[channel];
    if (!valid(s))
      return std::unexpected(error::invalid_state);
    return measured(s);
  }
  // Adds one interleaved frame (one sample per channel) to every channel, or to none:
  // `unbound`, `malformed_frame`, `alias` (the frame overlaps the processor or its
  // states), and per channel `nonfinite_input`, `invalid_state` or `count_overflow`
  // are all found before any channel changes.
  std::expected<void, fault> process(std::span<const float> frame) noexcept {
    if (state_.empty())
      return std::unexpected(fault{error::unbound});
    if (frame.size() != state_.size())
      return std::unexpected(fault{error::malformed_frame});
    if (memory_overlaps(frame.data(), frame.size_bytes(), this, sizeof(*this)) ||
        memory_overlaps(frame.data(), frame.size_bytes(), state_.data(), state_.size_bytes()))
      return std::unexpected(fault{error::alias});
    for (std::size_t c = 0; c < state_.size(); ++c) {
      if (!fmath::isfinite(frame[c]))
        return std::unexpected(fault{error::nonfinite_input, c});
      if (!valid(state_[c]))
        return std::unexpected(fault{error::invalid_state, c});
      if (state_[c].count == std::numeric_limits<std::uint64_t>::max())
        return std::unexpected(fault{error::count_overflow, c});
    }
    // FLT_MAX^2 * UINT64_MAX < DBL_MAX. No arithmetic failure remains after preflight.
    for (std::size_t c = 0; c < state_.size(); ++c) {
      auto& s = state_[c];
      const double x = frame[c];
      accumulate(x, s.sum, s.sum_correction);
      accumulate(x * x, s.squares, s.squares_correction);
      s.peak = std::max(s.peak, fmath::fabs(x));
      ++s.count;
      if (fmath::fabs(x) > 1)
        ++s.over_unity;
    }
    return {};
  }
};

// The same measurements in an object that holds its memory, takes whole blocks and refuses
// nothing:
//
//   meter level(stereo(48000));
//   level.process(block);
//   level.read(0).rms_db();   // of the left channel
//
// For the audio thread: nothing allocates, locks or throws after the constructor. The same
// sound gives the same numbers whatever blocks it comes in.
template <unsigned Room>
class meter {
  static_assert(Room > 0, "a meter needs room for a channel");

public:
  // Throws: `invalid_argument` with `invalid_rate` for a rate that is not from 1 to
  // 10,000,000, `invalid_channels` for no channels, or `too_many_channels` for more than
  // there is room for.
  explicit meter(layout<Room> like) : form_{like.rate, like.channels} {
    if (!(like.rate >= 1 && like.rate <= 1e7))
      raise<invalid_argument>(error::invalid_rate);
    if (like.channels == 0)
      raise<invalid_argument>(error::invalid_channels);
    if (like.channels > Room)
      raise<invalid_argument>(error::too_many_channels);
  }

  // Hears a block and returns how many of its samples were no numbers, and silence here.
  // `block` is whole frames, the channels side by side: anything else is a mistake of the
  // program, and panics.
  std::size_t process(std::span<const float> block) noexcept {
    VTR_ASSERT(block.size() % form_.channels == 0);
    std::size_t replaced = 0;
    for (std::size_t i = 0; i < block.size(); ++i) {
      auto& one = channels_[i % form_.channels];
      const double sample = static_cast<double>(block[i]);
      const bool good = fmath::isfinite(sample);
      const double heard = good ? sample : 0;
      replaced += good ? 0 : 1;
      accumulate(heard, one.sum, one.sum_correction);
      accumulate(heard * heard, one.squares, one.squares_correction);
      one.peak = std::max(one.peak, fmath::fabs(heard));
      ++one.count;
      one.over_unity += fmath::fabs(heard) > 1 ? 1 : 0;
    }
    return replaced;
  }
  // The measurements of a channel so far, the first being 0. A channel that is not there is
  // a mistake of the program, and panics.
  [[nodiscard]] reading read(unsigned channel) const noexcept {
    VTR_ASSERT(channel < form_.channels);
    return measured(channels_[channel]);
  }
  // Forgets what was heard.
  void reset() noexcept { channels_.fill({}); }
  [[nodiscard]] audio_sample::form form() const noexcept { return form_; }

private:
  std::array<channel_state, Room> channels_{};
  audio_sample::form form_;
};
} // namespace vtr::audio_meter
