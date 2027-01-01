// Errors thrown while opening, starting or using a hosted audio endpoint.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::audio_output {

// Failures thrown while opening or starting a hosted endpoint, or reported by a lost device.
enum class error : std::uint8_t {
  invalid_request,
  invalid_state,
  device_open_failed,
  device_start_failed,
  device_lost
};

[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::invalid_request:
    return "the audio output request or callback is invalid";
  case error::invalid_state:
    return "the audio output endpoint is in the wrong state";
  case error::device_open_failed:
    return "the audio output device could not be opened";
  case error::device_start_failed:
    return "the audio output device could not be started";
  case error::device_lost:
    return "the audio output device was lost";
  }
  return "unknown audio output error";
}

inline constexpr vtr::error_domain audio_output_error_domain{
    "audio-output",
    [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const vtr::error_domain& domain_of(error) noexcept { return audio_output_error_domain; }
constexpr vtr::errc to_errc(error why) noexcept {
  switch (why) {
  case error::invalid_request:
    return vtr::errc::invalid_argument;
  case error::invalid_state:
    return vtr::errc::closed;
  case error::device_open_failed:
  case error::device_start_failed:
  case error::device_lost:
    return vtr::errc::io_failure;
  }
  return vtr::errc::io_failure;
}

constexpr auto errors_of(error) noexcept {
  return vtr::list_errors<error>("audio-output",
                                 {{error::invalid_request, "invalid request"},
                                  {error::invalid_state, "endpoint state conflict"},
                                  {error::device_open_failed, "device open failed"},
                                  {error::device_start_failed, "device start failed"},
                                  {error::device_lost, "device lost"}});
}

} // namespace vtr::audio_output
