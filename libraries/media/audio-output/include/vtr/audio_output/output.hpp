// Hosted audio endpoints: a device produces bounded, whole-frame blocks for a callback.
#pragma once

#include <concepts>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vtr/audio_output/error.hpp>
#include <vtr/time/time.hpp>

namespace vtr::audio_output {

// The exact rate and channel count requested from a device, and a preferred callback size.
// A preferred size is advice: a device may call render with any positive whole-frame block
// up to format::max_callback_frames.
struct request {
  std::uint32_t sample_rate = 48'000;
  std::uint16_t channels = 2;
  std::uint32_t preferred_frames_per_callback = 480;
};

// The exact rate and channel count accepted by the device, and the maximum callback size.
struct format {
  std::uint32_t sample_rate = 0;
  std::uint16_t channels = 0;
  std::uint32_t max_callback_frames = 0;
};

// `context` must be ready before start is called and outlive it until stop has returned a
// terminal result. One backend thread calls `render` at a time. It fills every sample in the
// span, takes no lock, allocates nothing and returns within the duration represented by the
// block. Once stop is requested, no new callback starts; only one already in flight may finish.
struct callback {
  void* context = nullptr;
  void (*render)(void*, std::span<float>) noexcept = nullptr;
};

// The backend lifecycle state reported by stats().
enum class state : std::uint8_t { closed, open, running, device_lost };

// Ordinary outcomes of trying to find a usable default endpoint. System failures throw.
enum class open_outcome : std::uint8_t { no_device, unsupported_format };

// Whether stop waits for queued samples to play or discards them immediately.
enum class stop_mode : std::uint8_t { drain, discard };

// Terminal stop outcomes, plus the two nonterminal results documented below.
enum class stop_result : std::uint8_t {
  drained,
  discarded,
  device_lost,
  timed_out,
  not_started,
  called_from_callback
};

// A backend publishes an atomic snapshot. `last_error` is empty until a device failure.
// `reported_xruns` is meaningful only when `xrun_count_supported` is true.
struct stats {
  state status = state::closed;
  std::optional<error> last_error{};
  std::uint64_t callback_calls = 0;
  std::uint64_t frames_rendered = 0;
  std::uint64_t callback_deadline_misses = 0;
  std::uint64_t reported_xruns = 0;
  bool xrun_count_supported = false;
};

// Hosted backends implement this contract with static composition.
//
// `open` negotiates exact rate/channels and reports the largest callback block. It invokes no
// callback. Invalid requests throw `invalid_argument`; an already open/running backend throws
// `state_conflict`; operating-system failures throw `io_failure`. No default endpoint or an
// unsupported exact format are ordinary outcomes.
//
// `start` requires an open backend and a non-null render function. It never invokes the callback
// inline; after successful start, the device thread may begin concurrently before the caller
// observes the return. A failure releases acquired resources and invokes no callback. Invalid
// state throws `state_conflict`, an invalid callback throws `invalid_argument`, and device errors
// throw `io_failure`.
//
// `stop`'s positive timeout bounds device waits and drain. On timeout it aborts queued output,
// wakes the device wait and joins the one callback already in flight before returning. The
// timeout does not include that callback's execution time; the callback contract bounds it.
// `drain` starts no new callbacks and waits for already queued samples to reach the device.
// `discard` skips that wait. Terminal results guarantee there will be no further callback.
// Calling stop from the callback returns `called_from_callback` without stopping it. Stopping
// an open but unstarted device closes it and returns `discarded`; stopping a closed one returns
// `not_started`. Device loss is reported in stats and by stop if it races a stop.
//
// The destructor is nonthrowing and stops/discards and joins. A conforming callback is bounded,
// so it cannot hold destruction indefinitely.
template <class Backend>
concept output_backend = requires(Backend& backend, const request& requested, callback render,
                                  stop_mode mode, vtr::time::duration timeout) {
  { backend.open(requested) } -> std::same_as<std::expected<format, open_outcome>>;
  { backend.start(render) } -> std::same_as<void>;
  { backend.stop(mode, timeout) } -> std::same_as<stop_result>;
  { backend.stats() } -> std::same_as<audio_output::stats>;
};

} // namespace vtr::audio_output
