// A streaming float32 meter: per channel, the cumulative sample peak, signed DC (mean),
// RMS, sample count and count of samples above unity, from interleaved frames.
//
// The caller owns one `channel_state` per channel (`requirements`), binds it, feeds one
// frame per `process` and reads any channel at any time. Sums are Neumaier-compensated
// in binary64; values are promoted to double before squaring, so no finite float input
// can overflow before the count does. A refused frame changes no channel, and errors
// are not sticky. Sample peak is not true peak; nothing here is loudness (BS.1770).
// No allocation, no audio retained, no lookahead.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <vtr/core/memory.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::audio_meter {
// `invalid_channels`: zero channels, or a channel index out of range; `storage`: a
// short state span; `malformed_frame`: a frame whose size is not the channel count;
// `invalid_state`: a channel state that fails `valid`; `count_overflow`: a channel has
// counted 2^64 - 1 samples.
enum class error {
  unbound,
  invalid_channels,
  size_overflow,
  storage,
  alias,
  malformed_frame,
  nonfinite_input,
  invalid_state,
  count_overflow
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::unbound:
    return "the meter is not set up yet";
  case error::invalid_channels:
    return "a meter needs at least one channel";
  case error::size_overflow:
    return "too many channels, or too long a block";
  case error::storage:
    return "the memory given for the meter is too small";
  case error::alias:
    return "two pieces of memory overlap";
  case error::malformed_frame:
    return "a frame has not one sample for each channel";
  case error::nonfinite_input:
    return "a sample is infinite, or not a number";
  case error::invalid_state:
    return "what the meter remembers of the sound is damaged: reset it";
  case error::count_overflow:
    return "the meter has counted as far as it can: reset it";
  }
  return "unknown error";
}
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
    if (!s.count)
      return reading{};
    const double n = static_cast<double>(s.count);
    return reading{s.peak, (s.sum + s.sum_correction) / n,
                   fmath::sqrt((s.squares + s.squares_correction) / n), s.count, s.over_unity};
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
} // namespace vtr::audio_meter
