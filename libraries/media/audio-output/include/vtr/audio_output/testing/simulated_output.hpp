// A deterministic endpoint for contract tests and playback without a physical device.
#pragma once

#include <vtr/audio_output/backend_support/callback_gate.hpp>
#include <vtr/audio_output/output.hpp>

#include <limits>

namespace vtr::audio_output::testing {

// Faults the portable endpoint model can inject. It does not model an OS thread or device queue.
struct simulated_options {
  bool available = true;
  bool supports_format = true;
  bool fail_open = false;
  bool fail_start = false;
  bool drain_times_out = false;
  bool drain_loses_device = false;
};

// Calls the supplied callback only when render() is invoked by its test driver. The callback is
// single-threaded, and the model has no queued device samples, so drain completes immediately.
class simulated_output {
public:
  explicit simulated_output(simulated_options options = {}) noexcept : options_(options) {}

  [[nodiscard]] std::expected<format, open_outcome> open(const request& requested) {
    if (requested.sample_rate == 0 || requested.channels == 0 ||
        requested.preferred_frames_per_callback == 0)
      vtr::raise<vtr::invalid_argument>(error::invalid_request);
    if (stats_.status != state::closed)
      vtr::raise<vtr::state_conflict>(error::invalid_state);
    if (!options_.available)
      return std::unexpected(open_outcome::no_device);
    if (!options_.supports_format)
      return std::unexpected(open_outcome::unsupported_format);
    if (options_.fail_open)
      vtr::raise<vtr::io_failure>(error::device_open_failed);
    actual_ = {.sample_rate = requested.sample_rate,
               .channels = requested.channels,
               .max_callback_frames = requested.preferred_frames_per_callback};
    stats_ = {.status = state::open};
    return actual_;
  }

  void start(callback render) {
    if (stats_.status != state::open)
      vtr::raise<vtr::state_conflict>(error::invalid_state);
    if (render.render == nullptr)
      vtr::raise<vtr::invalid_argument>(error::invalid_request);
    if (options_.fail_start) {
      stats_ = {};
      vtr::raise<vtr::io_failure>(error::device_start_failed);
    }
    callback_ = render;
    callback_gate_.reset();
    stats_.status = state::running;
  }

  [[nodiscard]] stop_result stop(stop_mode mode, vtr::time::duration timeout) {
    if (in_callback_)
      return stop_result::called_from_callback;
    if (timeout.ns <= 0)
      vtr::raise<vtr::invalid_argument>(error::invalid_request);
    if (stats_.status == state::closed)
      return stop_result::not_started;
    callback_gate_.request_stop();
    const bool lost = stats_.status == state::device_lost ||
                      (mode == stop_mode::drain && options_.drain_loses_device);
    if (lost) {
      stats_.last_error = error::device_lost;
      stats_.status = state::device_lost;
    }
    stats_.status = state::closed;
    callback_ = {};
    if (lost)
      return stop_result::device_lost;
    if (mode == stop_mode::drain && options_.drain_times_out)
      return stop_result::timed_out;
    if (mode == stop_mode::drain)
      return stop_result::drained;
    return stop_result::discarded;
  }

  // The test driver supplies one valid block; the callback fills all its samples.
  void render(std::span<float> block) {
    if (stats_.status != state::running)
      vtr::raise<vtr::state_conflict>(error::invalid_state);
    if (block.empty() || block.size() % actual_.channels != 0 ||
        block.size() / actual_.channels > actual_.max_callback_frames)
      vtr::raise<vtr::invalid_argument>(error::invalid_request);
    if (!callback_gate_.begin())
      vtr::raise<vtr::state_conflict>(error::invalid_state);
    in_callback_ = true;
    callback_.render(callback_.context, block);
    callback_gate_.end();
    in_callback_ = false;
    if (stats_.callback_calls != std::numeric_limits<std::uint64_t>::max())
      ++stats_.callback_calls;
    const std::uint64_t frames = block.size() / actual_.channels;
    if (frames > std::numeric_limits<std::uint64_t>::max() - stats_.frames_rendered)
      stats_.frames_rendered = std::numeric_limits<std::uint64_t>::max();
    else
      stats_.frames_rendered += frames;
  }

  // Simulates endpoint removal between callbacks. No further callback may be invoked.
  void lose_device() noexcept {
    if (stats_.status == state::running) {
      stats_.status = state::device_lost;
      stats_.last_error = error::device_lost;
    }
  }

  [[nodiscard]] audio_output::stats stats() const noexcept { return stats_; }

private:
  simulated_options options_;
  format actual_{};
  callback callback_{};
  audio_output::backend_support::callback_gate callback_gate_{};
  audio_output::stats stats_{};
  bool in_callback_ = false;
};

} // namespace vtr::audio_output::testing
