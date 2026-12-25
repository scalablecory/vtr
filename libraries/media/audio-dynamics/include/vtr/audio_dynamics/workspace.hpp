// The caller-owned storage of a dynamic band processor: how channels are linked into
// groups, and how much of each kind of state and scratch a binding needs. The library
// allocates nothing; `requirements` gives the sizes (with checked arithmetic) and
// `processor::bind` checks the spans against them.
#pragma once
#include <array>
#include <span>
#include <vtr/audio_dynamics/control.hpp>
#include <vtr/core/memory.hpp>
#include <vtr/signal_filter/section.hpp>

namespace vtr::audio_dynamics {
// Which channels share a controller. `map[c]` is channel c's group, below `groups`, and
// every group has at least one channel; an empty map means one group of all channels
// (and then `groups` must be 1). The map is borrowed for the binding.
struct link_layout {
  std::size_t channels, groups = 1;
  std::span<const std::size_t> map{};
};
// A group's member count and the weight (1 / members) its channels' band power gets in
// the group's mean; written by `processor::bind`.
struct group_geometry {
  std::size_t members = 0;
  double weight = 0;
  friend bool operator==(const group_geometry&, const group_geometry&) = default;
};
// The caller's storage for one binding, sized by `requirements`: a band-pass history per
// channel, a controller state and a geometry per group, and a scratch double per
// channel (`bands`) and per group (`energy`). Exclusive to the processor while bound.
struct workspace_view {
  std::span<signal_filter::section_state> band_states;
  std::span<group_state> controls;
  std::span<group_geometry> links;
  std::span<double> bands, energy;
};
// That storage itself, where the program knows both counts: give it to `bind`, and keep it for
// as long as the processor is bound. A temporary one does not convert.
template <std::size_t Channels, std::size_t Groups = 1>
struct workspace {
  static_assert(Groups >= 1 && Groups <= Channels);
  std::array<signal_filter::section_state, Channels> band_states{};
  std::array<group_state, Groups> controls{}; // `controls[0].gain_db`: how far it is down
  std::array<group_geometry, Groups> links{};
  std::array<double, Channels> bands{};
  std::array<double, Groups> energy{};

  // Not for a temporary one, which would be gone while the processor refers to it.
  constexpr operator workspace_view() & noexcept {
    return {band_states, controls, links, bands, energy};
  }
};
// The element counts `workspace_view`'s spans need, and their alignments.
struct storage {
  std::size_t band_states, groups, link_groups, band_scratch, energy_scratch;
  static constexpr auto state_alignment = alignof(signal_filter::section_state),
                        group_alignment = alignof(group_state),
                        link_alignment = alignof(group_geometry),
                        scratch_alignment = alignof(double);
};
// The storage for `channels` channels in `groups` groups. `invalid_groups` unless
// 1 <= groups <= channels; `size_overflow` when a span's byte size would overflow.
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
