#pragma once
#include <span>
#include <vtr/audio_dynamics/control.hpp>
#include <vtr/core/memory.hpp>
#include <vtr/signal_filter/section.hpp>

namespace vtr::audio_dynamics {
struct link_layout {
  std::size_t channels, groups = 1;
  std::span<const std::size_t> map{};
};
struct group_geometry {
  std::size_t members = 0;
  double weight = 0;
  friend bool operator==(const group_geometry&, const group_geometry&) = default;
};
struct workspace_view {
  std::span<signal_filter::section_state> band_states;
  std::span<group_state> controls;
  std::span<group_geometry> links;
  std::span<double> bands, energy;
};
struct storage {
  std::size_t band_states, groups, link_groups, band_scratch, energy_scratch;
  static constexpr auto state_alignment = alignof(signal_filter::section_state),
                        group_alignment = alignof(group_state),
                        link_alignment = alignof(group_geometry),
                        scratch_alignment = alignof(double);
};
inline std::expected<storage, error> requirements(std::size_t channels,
                                                  std::size_t groups = 1) noexcept {
  if (!channels || !groups || groups > channels)
    return std::unexpected(error::invalid_groups);
  const auto max = std::numeric_limits<std::size_t>::max();
  if (channels > max / sizeof(signal_filter::section_state) || channels > max / sizeof(double) ||
      groups > max / sizeof(group_state) || groups > max / sizeof(group_geometry) ||
      groups > max / sizeof(double) || channels > max / sizeof(std::size_t))
    return std::unexpected(error::size_overflow);
  return storage{channels, groups, groups, channels, groups};
}
} // namespace vtr::audio_dynamics
