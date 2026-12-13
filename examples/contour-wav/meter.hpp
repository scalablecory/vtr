#pragma once
#include "app.hpp"
#include <vtr/audio_meter/meter.hpp>
namespace wav_app {
struct meter_observer {
  vtr::audio_meter::processor& meter;
  std::optional<vtr::audio_meter::fault>& fault;
  std::expected<void, failure> operator()(std::span<const float> block) const noexcept {
    const auto channels = meter.channels();
    if (!channels || block.size() % channels) {
      fault = vtr::audio_meter::fault{vtr::audio_meter::error::malformed_frame};
      failure f{error::process};
      f.source = origin::observer;
      return std::unexpected(f);
    }
    for (std::size_t at = 0; at < block.size(); at += channels) {
      if (const auto r = meter.process(block.subspan(at, channels)); !r) {
        fault = r.error();
        failure f{error::process};
        f.source = origin::observer;
        return std::unexpected(f);
      }
    }
    return {};
  }
};
} // namespace wav_app
