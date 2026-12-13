#pragma once
#include <vtr/audio_dynamics/band.hpp>
#include <vtr/contour/model.hpp>

namespace vtr::contour {
// Explicit opt-in composition. Default model.hpp has no dynamics state/type.
struct dynamics_stage {
  using fault_detail = audio_dynamics::fault;
  audio_dynamics::processor* processor = nullptr;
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
      return conflict_fault();
    return std::nullopt;
  }
  fault_detail conflict_fault() const noexcept { return {audio_dynamics::error::alias}; }
  bool conflicts(const dynamics_stage& other) const noexcept {
    return processor && other.processor && processor->conflicts(*other.processor);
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
  std::expected<void, audio_process::fault> process(std::span<double> frame) noexcept {
    const auto r = processor->process(frame);
    if (!r)
      return std::unexpected(
          audio_process::fault{audio_process::error::stage_failure, r.error().channel, 0});
    return {};
  }
};
using dynamic_cascade = audio_process::basic_cascade<dynamics_stage>;
} // namespace vtr::contour
