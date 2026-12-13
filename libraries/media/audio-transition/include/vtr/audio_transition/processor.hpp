#pragma once
#include <vtr/audio_process/cascade.hpp>

namespace vtr::audio_transition {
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
enum class bank_role { source, target };
enum class phase { unbound, idle, warming, fading, returning, failed };
enum class admission { accepted, unchanged };
struct options {
  std::size_t fade_frames = 2, warmup_frames = 0;
};
struct storage {
  std::size_t source, target;
  static constexpr auto alignment = alignof(double);
};
struct workspace_view {
  std::span<double> source, target;
};
inline std::expected<storage, error> requirements(std::size_t channels) noexcept {
  if (!channels)
    return std::unexpected(error::invalid_parameter);
  if (channels > std::numeric_limits<std::size_t>::max() / (2 * sizeof(double)))
    return std::unexpected(error::size_overflow);
  return storage{channels, channels};
}
// Banks are synchronous, float32-input/double-output, one-frame streaming nodes.
// Selected stages must provide recursive ready/aliases/conflicts predicates.
template <class Bank>
class processor {
  static_assert(std::is_same_v<typename Bank::output_type, double>);

public:
  struct fault {
    error code;
    bank_role bank = bank_role::source;
    std::optional<typename Bank::progress_type> cause{};
  };
  struct progress {
    std::size_t consumed = 0, produced = 0;
    audio_process::reason why = audio_process::reason::need_input;
    std::optional<fault> detail{};
  };

private:
  Bank* active_ = nullptr;
  Bank* target_ = nullptr;
  workspace_view work_{};
  std::size_t channels_ = 0, warmup_ = 0, length_ = 0, position_ = 0;
  double last_weight_ = 0, return_weight_ = 0;
  phase phase_ = phase::unbound;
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
  static constexpr std::size_t input_window_frames = 1, output_window_frames = 1;
  phase lifecycle() const noexcept { return phase_; }
  Bank* active_bank() const noexcept { return active_; }
  Bank* target_bank() const noexcept { return target_; }
  fault last_fault() const noexcept { return fault_; }
  double target_weight() const noexcept { return last_weight_; }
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
  void reset() noexcept {
    target_ = nullptr;
    if (active_)
      active_->reset();
    phase_ = active_ ? phase::idle : phase::unbound;
    warmup_ = length_ = position_ = 0;
    last_weight_ = return_weight_ = 0;
    fault_ = {error::unbound};
  }
  void unbind() noexcept {
    active_ = target_ = nullptr;
    work_ = {};
    channels_ = warmup_ = length_ = position_ = 0;
    last_weight_ = return_weight_ = 0;
    phase_ = phase::unbound;
    fault_ = {error::unbound};
  }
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
      // Compute every channel before publishing, including range checks.
      for (std::size_t c = 0; c < channels_; ++c) {
        const double value =
            weight == 0 ? work_.source[c]
                        : (weight == 1 ? work_.target[c]
                                       : (1 - weight) * work_.source[c] + weight * work_.target[c]);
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
