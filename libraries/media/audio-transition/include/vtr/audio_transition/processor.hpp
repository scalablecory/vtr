// A structural change between two filter banks without a click: the processor plays an active bank
// and, on `transition_to`, runs a separately prepared target bank beside it (an optional warmup,
// publishing the source), then fades from source to target and makes the target active once the
// last fade frame commits. `cancel` fades back to the source from the last published weight.
//
// Lifecycle (`phase`): unbound -> `bind` -> idle -> `transition_to` -> warming -> fading -> idle
// (target now active); `cancel` from warming drops the target at once, from fading goes through
// returning -> idle. A failure is sticky (phase failed) until `reset` (resets only the active bank
// and releases the target) or `unbind` (releases both banks, resetting neither). The active bank is
// borrowed until replaced or unbound, the target from accepted admission until the fade or
// cancellation completes; neither may be processed, reset, rebound or moved by the caller
// meanwhile. Output frames commit whole; a bank may advance on a failed frame. Weights are linear
// and sum to one, unless the type says `shape::equal_power`; output is converted to float32 once,
// and values beyond float32 fail rather than clip. No allocation.
#pragma once
#include <vtr/audio_process/cascade.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::audio_transition {
// `busy`: a bind during a transition, a transition while one runs, or a second cancel;
// `not_ready`: a bank not ready or with another channel count; `bank_failure`: a bank
// produced no frame (the fault carries its progress); `output_overflow`: a mixed sample
// beyond float32.
enum class error {
  unbound,
  invalid_parameter,
  size_overflow,
  storage,
  alias,
  busy,
  not_ready,
  malformed_view,
  nonfinite_input,
  bank_failure,
  output_overflow
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::unbound:
    return "there is no effect yet to change from";
  case error::invalid_parameter:
    return "a setting of the change is out of its range";
  case error::size_overflow:
    return "too many channels, or too long a block";
  case error::storage:
    return "the memory given for the change is too small";
  case error::alias:
    return "two effects share memory";
  case error::busy:
    return "another change is under way";
  case error::not_ready:
    return "the new effect is not set up, or for other channels";
  case error::malformed_view:
    return "a block does not hold whole frames";
  case error::nonfinite_input:
    return "a sample is infinite, or not a number";
  case error::bank_failure:
    return "an effect failed in the middle of the sound";
  case error::output_overflow:
    return "the sound has grown out of all bounds";
  }
  return "unknown error";
}
// Which bank a fault came from.
enum class bank_role { source, target };
// The processor's state; the transitions are at the top of this file.
enum class phase { unbound, idle, warming, fading, returning, failed };
// `transition_to`'s answer: the target was accepted, or it has the same settled
// configuration as the active bank, so nothing changes (the target is not borrowed).
enum class admission { accepted, unchanged };
// A transition's timing in frames: `warmup_frames` with both banks running and the
// source published, then `fade_frames` (at least 2) of fade.
struct options {
  std::size_t fade_frames = 2, warmup_frames = 0;
};
// How loud both banks are together during the fade, chosen by the processor's type. `linear`:
// the weights sum to one, for two versions of one sound. `equal_power`: their squares do, for
// two sounds that have nothing to do with each other, which linear weights make 3 dB softer
// half way. Two like sounds are 3 dB louder there with it.
enum class shape { linear, equal_power };
// The doubles each of the two frame buffers needs (one per channel), and alignment.
struct storage {
  std::size_t source, target;
  static constexpr auto alignment = alignof(double);
};
// The caller's two disjoint frame buffers, one per bank's output, exclusive to the
// processor while bound.
struct workspace_view {
  std::span<double> source, target;
};
// The storage for `channels` channels: `invalid_parameter` for zero, `size_overflow`
// when the buffers' byte size would overflow.
inline std::expected<storage, error> requirements(std::size_t channels) noexcept {
  if (!channels)
    return std::unexpected(error::invalid_parameter);
  if (channels > std::numeric_limits<std::size_t>::max() / (2 * sizeof(double)))
    return std::unexpected(error::size_overflow);
  return storage{channels, channels};
}
// Banks are synchronous, float32-input/double-output, one-frame streaming nodes.
// Selected stages must provide recursive ready/aliases/conflicts predicates.
// The Bank protocol (what `audio_process::basic_cascade<Stage, double>` provides):
// `output_type` (double), `progress_type` (with `produced`), `ready()`, `channels()`,
// `aliases(pointer, bytes)`, `conflicts(const Bank&)`, `same_configuration(const
// Bank&)`, `reset()` and `process(span<const float>, span<double>, budget)` returning
// a `progress_type`. A cascade's wet stage must supply `ready` and `conflicts`, or the
// cascade is never ready and always conflicts (cascade.hpp), and transitions are refused.
template <class Bank, shape Shape = shape::linear>
class processor {
  static_assert(std::is_same_v<typename Bank::output_type, double>);

public:
  // A sticky failure: its error, the bank it came from, and that bank's progress when
  // the bank itself failed (`bank_failure`).
  struct fault {
    error code;
    bank_role bank = bank_role::source;
    std::optional<typename Bank::progress_type> cause{};
  };
  // What a `process` call did: frames read and written, why it stopped, and the fault
  // when it stopped on one.
  struct progress {
    std::size_t consumed = 0, produced = 0;
    audio_process::reason why = audio_process::reason::need_input;
    std::optional<fault> detail{};
  };

private:
  // The borrowed banks: the one being published, and the one being faded to (null when
  // no transition is under way).
  Bank* active_ = nullptr;
  Bank* target_ = nullptr;
  workspace_view work_{};
  // Bound channel count; warmup frames left; fade or return length and the frames of it
  // done.
  std::size_t channels_ = 0, warmup_ = 0, length_ = 0, position_ = 0;
  // The target weight of the last published frame, and the weight a return starts from.
  double last_weight_ = 0, return_weight_ = 0;
  phase phase_ = phase::unbound;
  // The sticky failure, or `{error::unbound}` when none.
  fault fault_{error::unbound};
  bool overlaps_work(const void* p, std::size_t n) const noexcept {
    return memory_overlaps(p, n, this, sizeof(*this)) ||
           memory_overlaps(p, n, work_.source.data(), work_.source.size_bytes()) ||
           memory_overlaps(p, n, work_.target.data(), work_.target.size_bytes());
  }
  bool bank_overlaps_work(const Bank& b) const noexcept {
    return b.aliases(this, sizeof(*this)) ||
           b.aliases(work_.source.data(), work_.source.size_bytes()) ||
           b.aliases(work_.target.data(), work_.target.size_bytes());
  }

public:
  processor() = default;
  processor(const processor&) = delete;
  processor& operator=(const processor&) = delete;
  processor(processor&&) = delete;
  processor& operator=(processor&&) = delete;
  // One frame in, one frame out: no lookahead.
  static constexpr std::size_t input_window_frames = 1, output_window_frames = 1;
  phase lifecycle() const noexcept { return phase_; }
  // The banks the processor borrows now: the caller may release a bank only when it is
  // neither of these.
  Bank* active_bank() const noexcept { return active_; }
  Bank* target_bank() const noexcept { return target_; }
  fault last_fault() const noexcept { return fault_; }
  // The target's weight in the last published frame (0 outside a fade).
  double target_weight() const noexcept { return last_weight_; }
  // Makes the ready `source` active, without resetting it, over the caller's `work`
  // (trimmed to `channels`). Only from unbound or idle (`busy` otherwise); then
  // `requirements`' errors, `storage`, `not_ready` (not ready, or another channel
  // count), `alias` (buffers overlapping each other, the processor or the bank).
  std::expected<void, error> bind(Bank& source, std::size_t channels,
                                  workspace_view work) noexcept {
    if (phase_ != phase::unbound && phase_ != phase::idle)
      return std::unexpected(error::busy);
    const auto need = requirements(channels);
    if (!need)
      return std::unexpected(need.error());
    if (work.source.size() < need->source || work.target.size() < need->target)
      return std::unexpected(error::storage);
    work.source = work.source.first(channels);
    work.target = work.target.first(channels);
    if (!source.ready() || source.channels() != channels)
      return std::unexpected(error::not_ready);
    if (memory_overlaps(work.source.data(), work.source.size_bytes(), work.target.data(),
                        work.target.size_bytes()) ||
        memory_overlaps(this, sizeof(*this), work.source.data(), work.source.size_bytes()) ||
        memory_overlaps(this, sizeof(*this), work.target.data(), work.target.size_bytes()) ||
        source.aliases(this, sizeof(*this)) ||
        source.aliases(work.source.data(), work.source.size_bytes()) ||
        source.aliases(work.target.data(), work.target.size_bytes()))
      return std::unexpected(error::alias);
    active_ = &source;
    target_ = nullptr;
    channels_ = channels;
    work_ = work;
    phase_ = phase::idle;
    last_weight_ = 0;
    fault_ = {error::unbound};
    return {};
  }
  // Starts a transition to `target`, from idle only; both histories and pending
  // controls are kept. `unchanged` when `target` has the active bank's configuration
  // (it is not borrowed). Errors: the sticky fault's code, `unbound`, `busy`,
  // `invalid_parameter` (fewer than 2 fade frames), `size_overflow` (warmup + fade),
  // `not_ready`, `alias` (the target overlaps the work buffers, conflicts with the
  // active bank, or is the active bank under another configuration).
  std::expected<admission, error> transition_to(Bank& target, options opt = {}) noexcept {
    if (phase_ == phase::failed)
      return std::unexpected(fault_.code);
    if (!active_)
      return std::unexpected(error::unbound);
    if (phase_ != phase::idle)
      return std::unexpected(error::busy);
    if (opt.fade_frames < 2)
      return std::unexpected(error::invalid_parameter);
    if (opt.warmup_frames > std::numeric_limits<std::size_t>::max() - opt.fade_frames)
      return std::unexpected(error::size_overflow);
    if (!active_->ready() || !target.ready() || target.channels() != channels_)
      return std::unexpected(error::not_ready);
    if (bank_overlaps_work(target))
      return std::unexpected(error::alias);
    if (&target != active_ && active_->conflicts(target))
      return std::unexpected(error::alias);
    if (active_->same_configuration(target))
      return admission::unchanged;
    if (&target == active_)
      return std::unexpected(error::alias);
    target_ = &target;
    warmup_ = opt.warmup_frames;
    length_ = opt.fade_frames;
    position_ = 0;
    last_weight_ = 0;
    phase_ = warmup_ ? phase::warming : phase::fading;
    return admission::accepted;
  }
  // Abandons the transition. While the last published target weight is 0 (warmup, or
  // the fade's first frame not yet past) the target is released at once and the phase
  // is idle; otherwise a return of `fade_frames`
  // (at least 2) from the last published weight back to the source starts, and the
  // target stays borrowed until it ends. Errors: the sticky fault's code, `unbound`,
  // `busy` (already returning), `invalid_parameter` (no transition, or too few frames).
  std::expected<void, error> cancel(std::size_t fade_frames = 2) noexcept {
    if (phase_ == phase::failed)
      return std::unexpected(fault_.code);
    if (!active_)
      return std::unexpected(error::unbound);
    if (phase_ == phase::returning)
      return std::unexpected(error::busy);
    if (!target_)
      return std::unexpected(error::invalid_parameter);
    if (last_weight_ == 0) {
      target_ = nullptr;
      phase_ = phase::idle;
      return {};
    }
    if (fade_frames < 2)
      return std::unexpected(error::invalid_parameter);
    return_weight_ = last_weight_;
    length_ = fade_frames;
    position_ = 0;
    phase_ = phase::returning;
    return {};
  }
  // Discards continuity: releases the target, resets the active bank and clears the
  // failure (idle when bound).
  void reset() noexcept {
    target_ = nullptr;
    if (active_)
      active_->reset();
    phase_ = active_ ? phase::idle : phase::unbound;
    warmup_ = length_ = position_ = 0;
    last_weight_ = return_weight_ = 0;
    fault_ = {error::unbound};
  }
  // Releases both banks and the work buffers without resetting either bank.
  void unbind() noexcept {
    active_ = target_ = nullptr;
    work_ = {};
    channels_ = warmup_ = length_ = position_ = 0;
    last_weight_ = return_weight_ = 0;
    phase_ = phase::unbound;
    fault_ = {error::unbound};
  }
  // Processes interleaved frames until the input is used up (`need_input`), the output
  // is full (`need_output`) or `budget` frames are written (`yielded`). Input and
  // output may be the same span but may not otherwise overlap each other, the
  // processor, its buffers or either bank (`alias`). A failure (`unbound`,
  // `malformed_view`, `alias`, `nonfinite_input`, `bank_failure`, `output_overflow`)
  // is sticky; the frames written before it stand.
  progress process(std::span<const float> input, std::span<float> output,
                   std::size_t budget = std::numeric_limits<std::size_t>::max()) noexcept {
    progress r;
    auto fail = [&](fault f) {
      fault_ = f;
      phase_ = phase::failed;
      r.detail = f;
      r.why = audio_process::reason::failed;
      return r;
    };
    if (phase_ == phase::failed)
      return fail(fault_);
    if (!active_)
      return fail({error::unbound});
    if (input.size() % channels_ || output.size() % channels_)
      return fail({error::malformed_view});
    const auto in_bytes = input.size_bytes(), out_bytes = output.size_bytes();
    if ((input.data() != output.data() &&
         memory_overlaps(input.data(), in_bytes, output.data(), out_bytes)) ||
        overlaps_work(input.data(), in_bytes) || overlaps_work(output.data(), out_bytes) ||
        active_->aliases(input.data(), in_bytes) || active_->aliases(output.data(), out_bytes) ||
        (target_ &&
         (target_->aliases(input.data(), in_bytes) || target_->aliases(output.data(), out_bytes))))
      return fail({error::alias});
    const auto frames = input.size() / channels_, capacity = output.size() / channels_;
    while (r.consumed < frames && r.produced < capacity && budget) {
      const auto frame = input.subspan(r.consumed * channels_, channels_);
      for (float x : frame)
        if (!fmath::isfinite(x))
          return fail({error::nonfinite_input});
      ++r.consumed;
      const auto source = active_->process(frame, work_.source, 1);
      if (source.produced != 1)
        return fail({error::bank_failure, bank_role::source, source});
      if (target_) {
        const auto target = target_->process(frame, work_.target, 1);
        if (target.produced != 1)
          return fail({error::bank_failure, bank_role::target, target});
      }
      double weight = 0;
      if (phase_ == phase::fading || phase_ == phase::returning) {
        const double fraction = position_ == length_ - 1 ? 1
                                                         : static_cast<double>(position_) /
                                                               static_cast<double>(length_ - 1);
        weight = phase_ == phase::returning ? return_weight_ * (1 - fraction) : fraction;
      }
      double old = 1 - weight, fresh = weight;
      if constexpr (Shape == shape::equal_power) {
        old = fmath::cos(weight * (fmath::pi / 2));
        fresh = fmath::sin(weight * (fmath::pi / 2));
      }
      // Compute every channel before publishing, including range checks.
      for (std::size_t c = 0; c < channels_; ++c) {
        const double value =
            weight == 0
                ? work_.source[c]
                : (weight == 1 ? work_.target[c] : old * work_.source[c] + fresh * work_.target[c]);
        if (!fmath::isfinite(value) || fmath::fabs(value) > std::numeric_limits<float>::max())
          return fail({error::output_overflow});
        work_.source[c] = value;
      }
      for (std::size_t c = 0; c < channels_; ++c)
        output[r.produced * channels_ + c] = static_cast<float>(work_.source[c]);
      ++r.produced;
      --budget;
      last_weight_ = weight;
      if (phase_ == phase::warming) {
        if (!--warmup_)
          phase_ = phase::fading;
      } else if (phase_ == phase::fading || phase_ == phase::returning) {
        if (++position_ == length_) {
          if (phase_ == phase::fading)
            active_ = target_;
          target_ = nullptr;
          phase_ = phase::idle;
          last_weight_ = 0;
        }
      }
    }
    r.why = r.consumed == frames ? audio_process::reason::need_input
            : !budget            ? audio_process::reason::yielded
                                 : audio_process::reason::need_output;
    return r;
  }
};
} // namespace vtr::audio_transition
