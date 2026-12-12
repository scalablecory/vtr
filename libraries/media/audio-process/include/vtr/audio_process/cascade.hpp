#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <vtr/signal_filter/section.hpp>

namespace vtr::audio_process {
using signal_filter::section_coefficients;
using signal_filter::section_state;
enum class error {
  unbound,
  invalid_parameter,
  size_overflow,
  short_storage,
  alias,
  invalid_coefficients,
  malformed_view,
  nonfinite_input,
  arithmetic_overflow,
  output_overflow
};
struct fault {
  error code;
  std::size_t channel = 0, section = 0;
};
struct storage {
  std::size_t states, scratch;
  static constexpr auto state_alignment = alignof(section_state),
                        scratch_alignment = alignof(double);
};
inline std::expected<storage, error> requirements(std::size_t channels,
                                                  std::size_t sections) noexcept {
  if (!channels)
    return std::unexpected(error::invalid_parameter);
  const auto max = std::numeric_limits<std::size_t>::max();
  if (sections > max / channels || channels * sections > max / sizeof(section_state) ||
      channels > max / sizeof(double) || sections > max / sizeof(section_coefficients))
    return std::unexpected(error::size_overflow);
  return storage{channels * sections, channels};
}
inline bool overlap(const void* a, std::size_t an, const void* b, std::size_t bn) noexcept {
  if (!an || !bn)
    return false;
  const auto x = reinterpret_cast<std::uintptr_t>(a), y = reinterpret_cast<std::uintptr_t>(b);
  return x <= y ? y - x < an : x - y < bn;
}
enum class reason { need_input, need_output, yielded, failed };
enum class phase { unbound, open, failed };
struct progress {
  std::size_t consumed = 0, produced = 0;
  reason why = reason::need_input;
  fault detail{};
};
class cascade {
  std::span<const section_coefficients> coefficients_{};
  std::span<section_state> state_{};
  std::span<double> scratch_{};
  std::size_t channels_ = 0;
  double strength_ = 1, gain_ = 1;
  phase phase_ = phase::unbound;
  fault fault_{error::unbound};

public:
  // Every call is synchronous. No input history/lookahead: one interleaved frame
  // of input and output is sufficient; caller advances by the returned counts.
  static constexpr std::size_t input_window_frames = 1, output_window_frames = 1;
  std::expected<void, error> bind(std::span<const section_coefficients> co, std::size_t channels,
                                  std::span<section_state> states, std::span<double> scratch,
                                  double strength = 1, double gain = 1) noexcept {
    const auto size = requirements(channels, co.size());
    if (!size)
      return std::unexpected(size.error());
    if (!fmath::isfinite(strength) || strength < 0 || strength > 1 || !fmath::isfinite(gain) ||
        gain < 0)
      return std::unexpected(error::invalid_parameter);
    if (states.size() < size->states || scratch.size() < size->scratch)
      return std::unexpected(error::short_storage);
    states = states.first(size->states);
    scratch = scratch.first(size->scratch);
    if (overlap(co.data(), co.size_bytes(), states.data(), states.size_bytes()) ||
        overlap(co.data(), co.size_bytes(), scratch.data(), scratch.size_bytes()) ||
        overlap(states.data(), states.size_bytes(), scratch.data(), scratch.size_bytes()))
      return std::unexpected(error::alias);
    for (const auto& c : co)
      if (!signal_filter::validate(c))
        return std::unexpected(error::invalid_coefficients);
    coefficients_ = co;
    state_ = states;
    scratch_ = scratch;
    channels_ = channels;
    strength_ = strength;
    gain_ = gain;
    reset();
    return {};
  }
  phase lifecycle() const noexcept { return phase_; }
  void reset() noexcept {
    std::fill(state_.begin(), state_.end(), section_state{});
    phase_ = channels_ ? phase::open : phase::unbound;
  }
  void unbind() noexcept { *this = cascade{}; }
  progress process(std::span<const float> input, std::span<float> output,
                   std::size_t budget = std::numeric_limits<std::size_t>::max()) noexcept {
    progress r;
    auto fail = [&](fault f) {
      phase_ = phase::failed;
      fault_ = f;
      r.why = reason::failed;
      r.detail = f;
      return r;
    };
    if (phase_ == phase::failed)
      return fail(fault_);
    if (phase_ == phase::unbound)
      return fail({error::unbound});
    if (input.size() % channels_ || output.size() % channels_)
      return fail({error::malformed_view});
    const auto in_bytes = input.size_bytes(), out_bytes = output.size_bytes();
    if ((input.data() != output.data() &&
         overlap(input.data(), in_bytes, output.data(), out_bytes)) ||
        overlap(input.data(), in_bytes, state_.data(), state_.size_bytes()) ||
        overlap(output.data(), out_bytes, state_.data(), state_.size_bytes()) ||
        overlap(input.data(), in_bytes, scratch_.data(), scratch_.size_bytes()) ||
        overlap(output.data(), out_bytes, scratch_.data(), scratch_.size_bytes()) ||
        overlap(input.data(), in_bytes, coefficients_.data(), coefficients_.size_bytes()) ||
        overlap(output.data(), out_bytes, coefficients_.data(), coefficients_.size_bytes()))
      return fail({error::alias});
    const auto in_frames = input.size() / channels_, out_frames = output.size() / channels_;
    while (r.consumed < in_frames && r.produced < out_frames && budget) {
      for (std::size_t c = 0; c < channels_; ++c)
        if (!fmath::isfinite(input[r.consumed * channels_ + c]))
          return fail({error::nonfinite_input, c});
      const auto at = r.consumed++ * channels_; // admitted even if arithmetic fails
      for (std::size_t c = 0; c < channels_; ++c) {
        double x = input[at + c];
        for (std::size_t s = 0; strength_ != 0 && s < coefficients_.size(); ++s) {
          auto& state = state_[c * coefficients_.size() + s];
          const auto next = signal_filter::evaluate(coefficients_[s], state, x);
          if (!signal_filter::finite(next))
            return fail({error::arithmetic_overflow, c, s});
          state = next.next;
          x = next.output;
        }
        const double dry = input[at + c];
        scratch_[c] = (strength_ == 0   ? dry
                       : strength_ == 1 ? x
                                        : (1 - strength_) * dry + strength_ * x) *
                      gain_;
        if (!fmath::isfinite(scratch_[c]) ||
            fmath::fabs(scratch_[c]) > std::numeric_limits<float>::max())
          return fail({error::output_overflow, c});
      }
      for (std::size_t c = 0; c < channels_; ++c)
        output[r.produced * channels_ + c] = static_cast<float>(scratch_[c]);
      ++r.produced;
      --budget;
    }
    r.why = r.consumed == in_frames ? reason::need_input
            : !budget               ? reason::yielded
                                    : reason::need_output;
    return r;
  }
};
} // namespace vtr::audio_process
