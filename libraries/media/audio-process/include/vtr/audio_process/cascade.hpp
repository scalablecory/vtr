// A cascade of second-order sections over interleaved float32 frames, with dry/wet
// strength, an output gain and an optional statically selected wet stage.
//
// Per frame and channel: the input runs through every section (binary64, the
// signal-filter recurrence), then the wet stage (if any) over the whole frame, then
// out = ((1 - strength) dry + strength wet) gain, checked against the output type's
// range. Strength 0 skips the sections and the stage. One frame of input and output is
// enough: no lookahead, no whole-stream buffer.
//
// Storage: the caller supplies `requirements(channels, sections)` worth of section
// states and scratch doubles, and borrows the coefficients to the cascade; all of it,
// and anything the stage borrows, must outlive the binding (until `unbind` or a
// rebind). Nothing may alias anything else, except that exact in-place float
// processing (input and output starting at the same address) is allowed.
//
// Lifecycle (`phase`): unbound -> `bind` (all checks first; a refused bind keeps the
// old binding) -> open -> failed (sticky: every later `process` returns the same
// fault) -> `reset` (clears states and the stage) or `unbind`. A frame is atomic at the
// output: a failure commits no part of it, though section states (and the stage) may
// have advanced and the input frame may count as consumed. No allocation, no
// exceptions, no global state; single-threaded.
#pragma once
#include <algorithm>
#include <array>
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
// Why a bind or a frame was refused. `invalid_parameter`: zero channels, or a strength
// outside [0, 1] or a negative or non-finite gain, or a stage that refuses the channel
// count; `short_storage`: a span below `requirements`; `invalid_coefficients`: a section
// `signal_filter::validate` refuses; `malformed_view`: a span that is not whole frames;
// `arithmetic_overflow`: a section result not finite; `output_overflow`: an output
// beyond the output type's range; `stage_failure`: for stages to report their own
// failure (the cascade passes a stage's fault through unchanged).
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

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::unbound:
    return "the effect is not set up yet";
  case error::invalid_parameter:
    return "a setting of the effect is out of its range";
  case error::size_overflow:
    return "too many channels or filters, or too long a block";
  case error::short_storage:
    return "the memory given for the effect is too small";
  case error::alias:
    return "two pieces of memory overlap by a part";
  case error::invalid_coefficients:
    return "a filter would grow louder without end, or its numbers are not finite";
  case error::malformed_view:
    return "a block does not hold whole frames";
  case error::nonfinite_input:
    return "a sample is infinite, or not a number";
  case error::arithmetic_overflow:
    return "the sound has grown out of all bounds inside the effect";
  case error::output_overflow:
    return "the sound is too loud for the kind of sample that comes out";
  case error::stage_failure:
    return "a stage of the effect failed";
  }
  return "unknown error";
}
// A failure and where: the channel and section concerned (0 when not tied to one).
struct fault {
  error code;
  std::size_t channel = 0, section = 0;
};
// The detail type of a stage that has none; selecting it adds no fields anywhere.
struct no_stage_detail {};
// The optional typed stage detail carried beside a base error; empty (no member) for
// `no_stage_detail`. Present only when the failure came from the stage.
template <class Detail>
struct fault_context {
  std::optional<Detail> stage_detail{};
};
template <>
struct fault_context<no_stage_detail> {};
// A detailed stage's bind error: the base code plus, when the stage refused, its
// detail.
template <class Detail>
struct binding_fault : fault_context<Detail> {
  error code;
  binding_fault(error e) : code(e) {}
  binding_fault(error e, Detail d) : fault_context<Detail>{d}, code(e) {}
};
// What a stage type's errors look like: plain `error` and no detail, or, for a stage
// declaring `fault_detail`, `binding_fault<fault_detail>` and detailed progress.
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
// The section states (channels x sections) and scratch doubles (one per channel) a
// binding needs, and their alignments.
struct storage {
  std::size_t states, scratch;
  static constexpr auto state_alignment = alignof(section_state),
                        scratch_alignment = alignof(double);
};
// The storage for `channels` channels of `sections` sections: `invalid_parameter` for
// zero channels, `size_overflow` when a byte size would overflow.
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
// The caller's storage for one binding, sized by `requirements`; exclusive to the
// cascade while bound.
struct workspace_view {
  std::span<section_state> states;
  std::span<double> scratch;
};
// That storage itself, where the program knows both counts: give it to `bind`, and keep it for
// as long as the cascade is bound. A temporary one does not convert.
template <std::size_t Sections, std::size_t Channels>
struct workspace {
  std::array<section_state, Sections * Channels> states{};
  std::array<double, Channels> scratch{};

  // Not for a temporary one, which would be gone while the cascade refers to it.
  constexpr operator workspace_view() & noexcept { return {states, scratch}; }
};
// Why `process` returned: all input consumed, output full, the frame budget spent, or a
// failure (the progress carries it).
enum class reason { need_input, need_output, yielded, failed };
// The cascade's state; the transitions are at the top of this file.
enum class phase { unbound, open, failed };
// What a `process` call did: input frames consumed and output frames produced, why it
// stopped, the fault when it failed, and (for a detailed stage) the stage's detail.
template <class Detail = no_stage_detail>
struct basic_progress : fault_context<Detail> {
  std::size_t consumed = 0, produced = 0;
  reason why = reason::need_input;
  fault detail{};
};
using progress = basic_progress<>;
// The wet-stage protocol. No concept states it yet: the cascade calls these members
// directly or probes them with `requires`, so a stage that omits a probed member still
// compiles and gets the fallback named below. Implementers to keep in step:
// `contour::dynamics_stage` (contour/dynamics.hpp), `serial_stage` (serial.hpp) and
// the tests' stage.
//
// Every stage:
//   - is default-constructible and copy-assignable (`bind` copies it in; `unbind`
//     assigns a default one);
//   - `bool aliases(const void* p, std::size_t n) const`: [p, p + n) overlaps memory
//     the stage uses (also the fallback for `conflicts_region`);
//   - `void reset()`: clears the stage's history (called by the cascade's `reset`,
//     hence by every successful `bind`);
//   - `std::expected<void, fault> process(std::span<double> frame)`: transforms one
//     frame (one double per channel, after the sections) in place; called only while
//     strength is not 0. Its error becomes the cascade's sticky fault unchanged (a
//     stage reports its own failure as `error::stage_failure`).
// A stage without `fault_detail` (untyped) also has:
//   - `bool valid(std::size_t channels) const`: it can run with that many channels
//     (`bind` fails with `invalid_parameter` otherwise).
// A stage with a type `fault_detail` (detailed) has instead of `valid`:
//   - `std::expected<void, fault_detail> validate(std::size_t channels) const`;
//   - `std::optional<fault_detail> alias_fault(const void* p, std::size_t n) const`:
//     used in place of `aliases` on the bind and process paths;
//   - `fault_detail last_fault() const`: the detail of the last `process` failure.
// Probed, with the fallback when absent:
//   - `bool ready(std::size_t channels) const`: absent, a cascade with this stage is
//     never `ready()`;
//   - `bool conflicts(const Stage& other) const`: absent, two such cascades always
//     conflict;
//   - `bool same_configuration(const Stage& other) const`: absent, never the same;
//   - `bool conflicts_region(const void* p, std::size_t n, bool exclusive) const`:
//     absent, `aliases(p, n)` is used whatever `exclusive` says.
// `serial_stage`'s children must be detailed and have `ready`, `same_configuration` and
// `conflicts_region`, plus `conflict_with` (serial.hpp).
// Borrows must survive until unbind.
// The empty stage: `cascade` selects it, and it adds no field and no work.
struct no_stage {
  bool valid(std::size_t) const noexcept { return true; }
  bool aliases(const void*, std::size_t) const noexcept { return false; }
  void reset() noexcept {}
};
// The cascade (see the top of this file), with the wet stage `WetStage` and output
// samples of `Output`: float, or double for a caller that mixes before its own float32
// conversion (then input and output may not overlap at all).
template <class WetStage = no_stage, class Output = float>
class basic_cascade {
  static_assert(std::is_same_v<Output, float> || std::is_same_v<Output, double>);
  // The borrowed coefficients, section states (channel-major: channel c's sections at
  // c * sections) and per-channel scratch; empty while unbound.
  std::span<const section_coefficients> coefficients_{};
  std::span<section_state> state_{};
  std::span<double> scratch_{};
  std::size_t channels_ = 0;
  // The dry/wet strength in [0, 1] and the output gain (>= 0), fixed at bind.
  double strength_ = 1, gain_ = 1;
  phase phase_ = phase::unbound;
  // The last failure (the sticky one while failed; `reset` does not clear it), and its
  // stage detail for a detailed stage (cleared by `reset`).
  fault fault_{error::unbound};
  [[no_unique_address]] WetStage stage_{};
  [[no_unique_address]] fault_context<typename stage_contract<WetStage>::detail> failure_{};

public:
  using output_type = Output;
  using binding_error = typename stage_contract<WetStage>::binding_error;
  using progress_type = basic_progress<typename stage_contract<WetStage>::detail>;
  // Every call is synchronous. No input history/lookahead: one interleaved frame
  // of input and output is sufficient; caller advances by the returned counts.
  static constexpr std::size_t input_window_frames = 1, output_window_frames = 1;
  // Binds the coefficients `co` (one set per section, shared by every channel), the
  // storage `work`, `strength`, `gain` and `stage`, then resets. The spans are trimmed to
  // `requirements`. Refusals change nothing: `requirements`' errors,
  // `invalid_parameter` (strength or gain), `short_storage`, `alias` (the cascade,
  // coefficients, states and scratch overlap, or the stage uses any of them),
  // `invalid_coefficients`, and the stage's own refusal (`invalid_parameter`, with its
  // detail for a detailed stage).
  std::expected<void, binding_error> bind(std::span<const section_coefficients> co,
                                          std::size_t channels, workspace_view work,
                                          double strength = 1, double gain = 1,
                                          WetStage stage = {}) noexcept {
    auto states = work.states;
    auto scratch = work.scratch;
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
    if (memory_overlaps(this, sizeof(*this), co.data(), co.size_bytes()) ||
        memory_overlaps(this, sizeof(*this), states.data(), states.size_bytes()) ||
        memory_overlaps(this, sizeof(*this), scratch.data(), scratch.size_bytes()))
      return std::unexpected(error::alias);
    if (memory_overlaps(co.data(), co.size_bytes(), states.data(), states.size_bytes()) ||
        memory_overlaps(co.data(), co.size_bytes(), scratch.data(), scratch.size_bytes()) ||
        memory_overlaps(states.data(), states.size_bytes(), scratch.data(), scratch.size_bytes()))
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
  phase lifecycle() const noexcept { return phase_; }
  std::size_t channels() const noexcept { return channels_; }
  // True when open, every section state finite, and the stage (if any) reports ready
  // (see the protocol above). A passive query, used before a transition.
  bool ready() const noexcept {
    if (phase_ != phase::open)
      return false;
    for (const auto& s : state_)
      if (!fmath::isfinite(s.z1) || !fmath::isfinite(s.z2))
        return false;
    if constexpr (std::is_same_v<WetStage, no_stage>)
      return true;
    else if constexpr (requires { stage_.ready(channels_); })
      return stage_.ready(channels_);
    else
      return false; // Custom transition stages must establish recursive readiness.
  }
  // True when [p, p + n) overlaps the cascade, its coefficients, states or scratch, or
  // memory the stage uses.
  bool aliases(const void* p, std::size_t n) const noexcept {
    if (memory_overlaps(p, n, this, sizeof(*this)) ||
        memory_overlaps(p, n, coefficients_.data(), coefficients_.size_bytes()) ||
        memory_overlaps(p, n, state_.data(), state_.size_bytes()) ||
        memory_overlaps(p, n, scratch_.data(), scratch_.size_bytes()))
      return true;
    if constexpr (!std::is_same_v<WetStage, no_stage>)
      return stage_.aliases(p, n);
    return false;
  }
  // True when the two cascades cannot run side by side: either writes memory the other
  // uses (sharing read-only coefficients is allowed), or their stages conflict.
  bool conflicts(const basic_cascade& other) const noexcept {
    if (other.conflicts_region(this, sizeof(*this), true) ||
        other.conflicts_region(state_.data(), state_.size_bytes(), true) ||
        other.conflicts_region(scratch_.data(), scratch_.size_bytes(), true) ||
        other.conflicts_region(coefficients_.data(), coefficients_.size_bytes(), false) ||
        conflicts_region(&other, sizeof(other), true) ||
        conflicts_region(other.state_.data(), other.state_.size_bytes(), true) ||
        conflicts_region(other.scratch_.data(), other.scratch_.size_bytes(), true) ||
        conflicts_region(other.coefficients_.data(), other.coefficients_.size_bytes(), false))
      return true;
    if constexpr (std::is_same_v<WetStage, no_stage>)
      return false;
    else if constexpr (requires { stage_.conflicts(other.stage_); })
      return stage_.conflicts(other.stage_);
    else
      return true;
  }
  // True when both are ready with equal channels, strength, gain and coefficient values
  // (not identity), and their stages say the same. Section states are not compared.
  bool same_configuration(const basic_cascade& other) const noexcept {
    if (!ready() || !other.ready() || channels_ != other.channels_ ||
        strength_ != other.strength_ || gain_ != other.gain_ ||
        !std::equal(coefficients_.begin(), coefficients_.end(), other.coefficients_.begin(),
                    other.coefficients_.end()))
      return false;
    if constexpr (std::is_same_v<WetStage, no_stage>)
      return true;
    else if constexpr (requires { stage_.same_configuration(other.stage_); })
      return stage_.same_configuration(other.stage_);
    else
      return false;
  }
  // True when [p, p + n) overlaps memory the cascade writes (itself, states, scratch),
  // or, when the caller will write it (`exclusive`), also the coefficients; then the
  // stage's answer.
  bool conflicts_region(const void* p, std::size_t n, bool exclusive) const noexcept {
    if (memory_overlaps(p, n, this, sizeof(*this)) ||
        memory_overlaps(p, n, state_.data(), state_.size_bytes()) ||
        memory_overlaps(p, n, scratch_.data(), scratch_.size_bytes()) ||
        (exclusive && memory_overlaps(p, n, coefficients_.data(), coefficients_.size_bytes())))
      return true;
    if constexpr (std::is_same_v<WetStage, no_stage>)
      return false;
    else if constexpr (requires { stage_.conflicts_region(p, n, exclusive); })
      return stage_.conflicts_region(p, n, exclusive);
    else
      return stage_.aliases(p, n);
  }
  // Clears the section states, the stage and the failed phase; open when bound.
  void reset() noexcept {
    std::fill(state_.begin(), state_.end(), section_state{});
    if constexpr (!std::is_same_v<WetStage, no_stage>)
      stage_.reset();
    phase_ = channels_ ? phase::open : phase::unbound;
    failure_ = {};
  }
  // Releases every borrow; the cascade is as default-constructed.
  void unbind() noexcept { *this = basic_cascade{}; }
  const WetStage& wet_stage() const noexcept { return stage_; }
  // Processes interleaved frames until the input is used up (`need_input`), the output
  // is full (`need_output`) or `budget` frames are produced (`yielded`). Float input and
  // output may start at the same address (exact in place); any other overlap with each other or
  // with the cascade's memory or the stage's is `alias`. Failures (`unbound`, `malformed_view`,
  // `alias`, `nonfinite_input`, `arithmetic_overflow`, `output_overflow`, the stage's
  // fault) are sticky. A frame whose arithmetic fails counts as consumed but produces
  // nothing; a non-finite input frame is not consumed.
  progress_type process(std::span<const float> input, std::span<Output> output,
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
    if (memory_overlaps(input.data(), in_bytes, this, sizeof(*this)) ||
        memory_overlaps(output.data(), out_bytes, this, sizeof(*this)) ||
        ((!std::is_same_v<Output, float> ||
          static_cast<const void*>(input.data()) != static_cast<const void*>(output.data())) &&
         memory_overlaps(input.data(), in_bytes, output.data(), out_bytes)) ||
        memory_overlaps(input.data(), in_bytes, state_.data(), state_.size_bytes()) ||
        memory_overlaps(output.data(), out_bytes, state_.data(), state_.size_bytes()) ||
        memory_overlaps(input.data(), in_bytes, scratch_.data(), scratch_.size_bytes()) ||
        memory_overlaps(output.data(), out_bytes, scratch_.data(), scratch_.size_bytes()) ||
        memory_overlaps(input.data(), in_bytes, coefficients_.data(), coefficients_.size_bytes()) ||
        memory_overlaps(output.data(), out_bytes, coefficients_.data(), coefficients_.size_bytes()))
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
              fmath::fabs(scratch_[c]) > std::numeric_limits<Output>::max())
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
              fmath::fabs(scratch_[c]) > std::numeric_limits<Output>::max())
            return fail({error::output_overflow, c});
        }
      }
      for (std::size_t c = 0; c < channels_; ++c)
        output[r.produced * channels_ + c] = static_cast<Output>(scratch_[c]);
      ++r.produced;
      --budget;
    }
    r.why = r.consumed == in_frames ? reason::need_input
            : !budget               ? reason::yielded
                                    : reason::need_output;
    return r;
  }
};
// The cascade with no stage and float output.
using cascade = basic_cascade<>;
} // namespace vtr::audio_process
