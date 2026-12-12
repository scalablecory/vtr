#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/core/memory.hpp>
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
  output_overflow,
  stage_failure
};
struct fault {
  error code;
  std::size_t channel = 0, section = 0;
};
struct no_stage_detail {};
template <class Detail>
struct fault_context {
  std::optional<Detail> stage_detail{};
};
template <>
struct fault_context<no_stage_detail> {};
template <class Detail>
struct binding_fault : fault_context<Detail> {
  error code;
  binding_fault(error e) : code(e) {}
  binding_fault(error e, Detail d) : fault_context<Detail>{d}, code(e) {}
};
template <class Stage, class = void>
struct stage_contract {
  using detail = no_stage_detail;
  using binding_error = error;
  static constexpr bool detailed = false;
};
template <class Stage>
struct stage_contract<Stage, std::void_t<typename Stage::fault_detail>> {
  using detail = typename Stage::fault_detail;
  using binding_error = binding_fault<detail>;
  static constexpr bool detailed = true;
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
using vtr::memory_overlaps;
inline bool overlap(const void* a, std::size_t an, const void* b, std::size_t bn) noexcept {
  return memory_overlaps(a, an, b, bn);
}
struct workspace_view {
  std::span<section_state> states;
  std::span<double> scratch;
};
enum class reason { need_input, need_output, yielded, failed };
enum class phase { unbound, open, failed };
template <class Detail = no_stage_detail>
struct basic_progress : fault_context<Detail> {
  std::size_t consumed = 0, produced = 0;
  reason why = reason::need_input;
  fault detail{};
};
// Preserve the original four aggregate elements on the unselected path.
template <>
struct basic_progress<no_stage_detail> {
  std::size_t consumed = 0, produced = 0;
  reason why = reason::need_input;
  fault detail{};
};
using progress = basic_progress<>;
// Optional stage protocol: valid(channels), aliases(pointer,bytes), reset(), and
// process(span<double>) -> expected<void,fault>. Borrows must survive until unbind.
struct no_stage {
  bool valid(std::size_t) const noexcept { return true; }
  bool aliases(const void*, std::size_t) const noexcept { return false; }
  void reset() noexcept {}
};
template <class WetStage = no_stage>
class basic_cascade {
  std::span<const section_coefficients> coefficients_{};
  std::span<section_state> state_{};
  std::span<double> scratch_{};
  std::size_t channels_ = 0;
  double strength_ = 1, gain_ = 1;
  phase phase_ = phase::unbound;
  fault fault_{error::unbound};
  [[no_unique_address]] WetStage stage_{};
  [[no_unique_address]] fault_context<typename stage_contract<WetStage>::detail> failure_{};

public:
  using binding_error = typename stage_contract<WetStage>::binding_error;
  using progress_type = basic_progress<typename stage_contract<WetStage>::detail>;
  // Every call is synchronous. No input history/lookahead: one interleaved frame
  // of input and output is sufficient; caller advances by the returned counts.
  static constexpr std::size_t input_window_frames = 1, output_window_frames = 1;
  std::expected<void, binding_error> bind(std::span<const section_coefficients> co,
                                          std::size_t channels, std::span<section_state> states,
                                          std::span<double> scratch, double strength = 1,
                                          double gain = 1, WetStage stage = {}) noexcept {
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
    if constexpr (!std::is_same_v<WetStage, no_stage>) {
      if constexpr (stage_contract<WetStage>::detailed) {
        const auto checked = stage.validate(channels);
        if (!checked)
          return std::unexpected(binding_error{error::invalid_parameter, checked.error()});
        for (const auto& view : {std::pair<const void*, std::size_t>{co.data(), co.size_bytes()},
                                 {states.data(), states.size_bytes()},
                                 {scratch.data(), scratch.size_bytes()}})
          if (const auto detail = stage.alias_fault(view.first, view.second))
            return std::unexpected(binding_error{error::alias, *detail});
      } else {
        if (!stage.valid(channels))
          return std::unexpected(error::invalid_parameter);
        if (stage.aliases(co.data(), co.size_bytes()) ||
            stage.aliases(states.data(), states.size_bytes()) ||
            stage.aliases(scratch.data(), scratch.size_bytes()))
          return std::unexpected(error::alias);
      }
    }
    coefficients_ = co;
    state_ = states;
    scratch_ = scratch;
    channels_ = channels;
    strength_ = strength;
    gain_ = gain;
    stage_ = stage;
    reset();
    return {};
  }
  std::expected<void, binding_error> bind(std::span<const section_coefficients> co,
                                          std::size_t channels, workspace_view work,
                                          double strength = 1, double gain = 1,
                                          WetStage stage = {}) noexcept {
    return bind(co, channels, work.states, work.scratch, strength, gain, stage);
  }
  phase lifecycle() const noexcept { return phase_; }
  void reset() noexcept {
    std::fill(state_.begin(), state_.end(), section_state{});
    if constexpr (!std::is_same_v<WetStage, no_stage>)
      stage_.reset();
    phase_ = channels_ ? phase::open : phase::unbound;
    failure_ = {};
  }
  void unbind() noexcept { *this = basic_cascade{}; }
  const WetStage& wet_stage() const noexcept { return stage_; }
  progress_type process(std::span<const float> input, std::span<float> output,
                        std::size_t budget = std::numeric_limits<std::size_t>::max()) noexcept {
    progress_type r;
    auto fail = [&](fault f) {
      phase_ = phase::failed;
      fault_ = f;
      r.why = reason::failed;
      r.detail = f;
      if constexpr (stage_contract<WetStage>::detailed)
        failure_.stage_detail = r.stage_detail;
      return r;
    };
    if (phase_ == phase::failed) {
      if constexpr (stage_contract<WetStage>::detailed)
        r.stage_detail = failure_.stage_detail;
      return fail(fault_);
    }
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
    if constexpr (!std::is_same_v<WetStage, no_stage>) {
      if constexpr (stage_contract<WetStage>::detailed) {
        for (const auto& view : {std::pair<const void*, std::size_t>{input.data(), in_bytes},
                                 {output.data(), out_bytes}})
          if (const auto detail = stage_.alias_fault(view.first, view.second)) {
            r.stage_detail = *detail;
            return fail({error::alias});
          }
      } else if (stage_.aliases(input.data(), in_bytes) || stage_.aliases(output.data(), out_bytes))
        return fail({error::alias});
    }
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
        if constexpr (std::is_same_v<WetStage, no_stage>) {
          const double dry = input[at + c];
          scratch_[c] = (strength_ == 0   ? dry
                         : strength_ == 1 ? x
                                          : (1 - strength_) * dry + strength_ * x) *
                        gain_;
          if (!fmath::isfinite(scratch_[c]) ||
              fmath::fabs(scratch_[c]) > std::numeric_limits<float>::max())
            return fail({error::output_overflow, c});
        } else {
          scratch_[c] = x;
        }
      }
      if constexpr (!std::is_same_v<WetStage, no_stage>) {
        if (strength_ != 0) {
          const auto result = stage_.process(scratch_);
          if (!result) {
            if constexpr (stage_contract<WetStage>::detailed)
              r.stage_detail = stage_.last_fault();
            return fail(result.error());
          }
        }
        for (std::size_t c = 0; c < channels_; ++c) {
          const double dry = input[at + c], x = scratch_[c];
          scratch_[c] = (strength_ == 0   ? dry
                         : strength_ == 1 ? x
                                          : (1 - strength_) * dry + strength_ * x) *
                        gain_;
          if (!fmath::isfinite(scratch_[c]) ||
              fmath::fabs(scratch_[c]) > std::numeric_limits<float>::max())
            return fail({error::output_overflow, c});
        }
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
using cascade = basic_cascade<>;
} // namespace vtr::audio_process
