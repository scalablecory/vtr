#pragma once
#include <vtr/audio_dynamics/band.hpp>
#include <vtr/contour/model.hpp>

namespace vtr::contour {
// Explicit opt-in composition. Default model.hpp has no dynamics state/type.
struct dynamics_stage {
  audio_dynamics::processor* processor = nullptr;
  bool valid(std::size_t channels) const noexcept {
    return processor && processor->bound(channels);
  }
  bool aliases(const void* p, std::size_t n) const noexcept {
    return processor && (audio_dynamics::overlap(p, n, processor, sizeof(*processor)) ||
                         processor->aliases(p, n));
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
