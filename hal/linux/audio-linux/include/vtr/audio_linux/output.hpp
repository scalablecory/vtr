// Linux's default ALSA playback endpoint, behind vtr::audio_output's block contract.
#pragma once

#include <vtr/audio_output/output.hpp>

namespace vtr::audio_linux {

// One ALSA default playback endpoint.
class output {
public:
  output();
  ~output();
  output(const output&) = delete;
  output& operator=(const output&) = delete;

  // Negotiates exact rate and channel count. No device or an unsupported format is an outcome.
  // Throws: `invalid_argument` for an invalid request; `state_conflict` while open/running;
  // `io_failure` for other ALSA errors.
  [[nodiscard]] std::expected<audio_output::format, audio_output::open_outcome>
  open(const audio_output::request& requested);

  // Starts one device thread. Throws: `invalid_argument` for an empty callback;
  // `state_conflict` unless open; `io_failure` if the device thread cannot start.
  void start(audio_output::callback render);

  // Stops callbacks, then drains or discards queued samples. The timeout bounds ALSA waits,
  // not the one callback already executing. Throws: `invalid_argument` for a nonpositive timeout;
  // `state_conflict` if called from neither open, running nor device-lost state.
  [[nodiscard]] audio_output::stop_result stop(audio_output::stop_mode mode,
                                               vtr::time::duration timeout);

  [[nodiscard]] audio_output::stats stats() const noexcept;

private:
  struct implementation;
  implementation* impl_ = nullptr;
};

} // namespace vtr::audio_linux
