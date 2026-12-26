#pragma once
#include "failure.hpp"
#include "settings.hpp"
#include <algorithm>
#include <expected>
#include <limits>
#include <span>
#include <vtr/wav/wav.hpp>
namespace wav_app {
inline std::expected<std::size_t, failure>
prepare(vtr::wav::description format, settings cfg,
        std::span<vtr::signal_filter::section_coefficients> sections) {
  if (cfg.bands.size() > std::numeric_limits<std::size_t>::max() - 4 ||
      sections.size() < cfg.bands.size() + 4)
    return std::unexpected(error::storage);
  const auto base = cfg.listener ? vtr::contour::filters_for(format.sample_rate, *cfg.listener)
                                 : vtr::contour::prepare(format.sample_rate, cfg.knobs);
  if (!base)
    return std::unexpected(base.error() == vtr::contour::error::invalid_rate
                               ? error::unsupported_rate
                               : error::design);
  if (const auto dynamic = vtr::audio_dynamics::prepare(format.sample_rate, cfg.dynamics); !dynamic)
    return std::unexpected(
        dynamics_failure(error::design, origin::dynamics_prepare, {dynamic.error()}));
  std::copy(base->begin(), base->end(), sections.begin());
  for (std::size_t i = 0; i < cfg.bands.size(); ++i) {
    const auto b = cfg.bands[i];
    auto co = vtr::filter_design::peaking(format.sample_rate, b.frequency, b.q, b.db);
    if (!co)
      return std::unexpected(error::design);
    sections[4 + i] = *co;
  }
  return 4 + cfg.bands.size();
}
} // namespace wav_app
