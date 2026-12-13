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
struct fault {
  error code;
  std::size_t channel = 0;
};
struct storage {
  std::size_t states;
  static constexpr auto alignment = alignof(double);
};
struct channel_state {
  double sum = 0, sum_correction = 0, squares = 0, squares_correction = 0, peak = 0;
  std::uint64_t count = 0, over_unity = 0;
  friend bool operator==(const channel_state&, const channel_state&) = default;
};
struct reading {
  double sample_peak = 0, dc = 0, rms = 0;
  std::uint64_t count = 0, over_unity = 0;
};
inline std::expected<storage, error> requirements(std::size_t channels) noexcept {
  if (!channels)
    return std::unexpected(error::invalid_channels);
  if (channels > std::numeric_limits<std::size_t>::max() / sizeof(channel_state))
    return std::unexpected(error::size_overflow);
  return storage{channels};
}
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
inline void accumulate(double x, double& sum, double& correction) noexcept {
  const double next = sum + x;
  correction += fmath::fabs(sum) >= fmath::fabs(x) ? (sum - next) + x : (x - next) + sum;
  sum = next;
}
// A meter borrows caller state until unbind/destruction; it never stores audio.
// Processing is one frame, all channels atomically. Errors are nonsticky.
class processor {
  std::span<channel_state> state_{};

public:
  processor() = default;
  processor(const processor&) = delete;
  processor& operator=(const processor&) = delete;
  processor(processor&&) = delete;
  processor& operator=(processor&&) = delete;
  static constexpr std::size_t input_window_frames = 1;
  std::size_t channels() const noexcept { return state_.size(); }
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
  void reset() noexcept { std::fill(state_.begin(), state_.end(), channel_state{}); }
  void unbind() noexcept { state_ = {}; }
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
