// The default Windows render endpoint as a hosted audio-output backend.
#pragma once

#include <vtr/audio_output/output.hpp>

namespace vtr::audio_output::windows {

// A WASAPI shared-mode endpoint. It accepts the exact float32 mix format of the Windows
// default render device; it does not resample, remap channels or convert sample types.
class output {
public:
  // Makes a closed backend. Throws: `std::bad_alloc`; `io_failure` (`device_open_failed`)
  // if its control thread or Windows event handles cannot be created.
  output();
  output(const output&) = delete;
  output& operator=(const output&) = delete;
  output(output&&) = delete;
  output& operator=(output&&) = delete;
  ~output() noexcept;

  // Opens the default render endpoint and negotiates exact rate/channels. Empty for no
  // endpoint or an unsupported mix format. Throws: `invalid_argument` (`invalid_request`) for
  // an invalid request; `state_conflict` (`invalid_state`) while open or running;
  // `io_failure` (`device_open_failed`) for COM or WASAPI failures; `std::bad_alloc`.
  [[nodiscard]] std::expected<audio_output::format, audio_output::open_outcome>
  open(const audio_output::request& requested);

  // Starts WASAPI and its device thread. The callback may begin concurrently after successful
  // start. Throws: `invalid_argument` (`invalid_request`) for a null callback;
  // `state_conflict` (`invalid_state`) unless open; `io_failure` (`device_start_failed` or
  // `device_lost`) for WASAPI failures; `std::bad_alloc`.
  void start(audio_output::callback render);

  // Stops rendering, then drains or discards. A positive timeout bounds device waits, not the
  // one callback already in flight. It returns only after that callback and the worker stop.
  // Calling from the callback returns `called_from_callback` without stopping it. Throws:
  // `invalid_argument` (`invalid_request`) for a nonpositive timeout.
  [[nodiscard]] audio_output::stop_result stop(audio_output::stop_mode mode,
                                               vtr::time::duration timeout);

  [[nodiscard]] audio_output::stats stats() const noexcept;

private:
  struct impl;
  impl* impl_ = nullptr;
};

static_assert(audio_output::output_backend<output>);

} // namespace vtr::audio_output::windows
