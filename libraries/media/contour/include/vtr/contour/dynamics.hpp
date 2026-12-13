// Contour with a dynamic band: a detailed wet stage (the protocol is in
// audio_process/cascade.hpp) that runs a caller-owned `audio_dynamics::processor` after
// the sections and before strength and gain, and the cascade type that selects it.
//
// Bind the processor first, then pass `{&processor}` as the cascade bind's last
// argument. The processor, its plan and all storage must outlive the cascade's
// binding. When the cascade reports `stage_failure`, the processor's `last_fault()`
// has the group and detail.
#pragma once
#include <vtr/audio_dynamics/band.hpp>
#include <vtr/contour/model.hpp>

namespace vtr::contour {
// Explicit opt-in composition. Default model.hpp has no dynamics state/type.
struct dynamics_stage {
  using fault_detail = audio_dynamics::fault;
  // The borrowed processor; null refuses every bind (as `unbound`).
  audio_dynamics::processor* processor = nullptr;
  // Bound with this channel count and ready; `unbound` otherwise, or the processor's
  // last fault (`invalid_state` in place of `unbound` when bound but not ready).
  std::expected<void, fault_detail> validate(std::size_t channels) const noexcept {
    if (!valid(channels))
      return std::unexpected(fault_detail{audio_dynamics::error::unbound});
    if (!processor->ready()) {
      auto f = processor->last_fault();
      if (f.code == audio_dynamics::error::unbound)
        f.code = audio_dynamics::error::invalid_state;
      return std::unexpected(f);
    }
    return {};
  }
  std::optional<fault_detail> alias_fault(const void* p, std::size_t n) const noexcept {
    if (aliases(p, n))
      return fault_detail{audio_dynamics::error::alias};
    return std::nullopt;
  }
  bool conflicts(const dynamics_stage& other) const noexcept {
    return processor && other.processor && processor->conflicts(*other.processor);
  }
  // `alias` when the two processors cannot run side by side (`conflicts`), or none.
  std::optional<fault_detail> conflict_with(const dynamics_stage& other) const noexcept {
    if (conflicts(other))
      return fault_detail{audio_dynamics::error::alias};
    return std::nullopt;
  }
  bool ready(std::size_t channels) const noexcept { return valid(channels) && processor->ready(); }
  bool same_configuration(const dynamics_stage& other) const noexcept {
    return processor && other.processor && processor->same_configuration(*other.processor);
  }
  bool conflicts_region(const void* p, std::size_t n, bool exclusive) const noexcept {
    return processor && processor->conflicts_region(p, n, exclusive);
  }
  fault_detail last_fault() const noexcept { return processor->last_fault(); }
  bool valid(std::size_t channels) const noexcept {
    return processor && processor->bound(channels);
  }
  bool aliases(const void* p, std::size_t n) const noexcept {
    return processor && processor->aliases(p, n);
  }
  void reset() noexcept {
    if (processor)
      processor->reset();
  }
  // Runs the processor on the frame; its failure becomes `stage_failure` at the
  // processor's channel (section 0), the detail staying in `last_fault()`.
  std::expected<void, audio_process::fault> process(std::span<double> frame) noexcept {
    const auto r = processor->process(frame);
    if (!r)
      return std::unexpected(
          audio_process::fault{audio_process::error::stage_failure, r.error().channel, 0});
    return {};
  }
};
// Contour's cascade with the dynamic band, float output.
using dynamic_cascade = audio_process::basic_cascade<dynamics_stage>;
} // namespace vtr::contour
