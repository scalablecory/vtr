# audio-linux: send client blocks to ALSA

A client needs to present its mixed blocks through the Linux audio service. `audio-linux`
opens ALSA's configured default playback endpoint and runs one bounded callback thread. If
you need another Linux audio stack, use its API directly until a backend for it is available.

## A first program

This example opens the configured default at 48 kHz stereo, sends silence, and discards the
queued block on stop.

<!-- example: examples/audio_linux_first.cpp -->
```cpp
#include <vtr/audio_linux/output.hpp>

#include <algorithm>
#include <cstdio>

void silence(void*, std::span<float> block) noexcept { std::ranges::fill(block, 0.0F); }

int main() {
  vtr::audio_linux::output endpoint;
  const auto opened =
      endpoint.open({.sample_rate = 48'000, .channels = 2, .preferred_frames_per_callback = 480});
  if (!opened) {
    std::puts(opened.error() == vtr::audio_output::open_outcome::no_device ? "no device"
                                                                           : "unsupported format");
    return 0;
  }
  endpoint.start({.context = nullptr, .render = silence});
  const auto stopped = endpoint.stop(vtr::audio_output::stop_mode::discard, vtr::time::seconds(1));
  std::printf("opened %u Hz, %u channels; stop %u\n", opened->sample_rate, opened->channels,
              static_cast<unsigned>(stopped));
}
```

<!-- output: examples/audio_linux_first.out -->
```text
opened 48000 Hz, 2 channels; stop 1
```

The null PCM configured by the test environment lets the example run without a physical
card. It confirms an ALSA endpoint path, not audible playback.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Open, start and stop

The request requires an exact sample rate and channel count. Keep the callback context alive
until stop returns; the device thread can begin callback work before `start` returns to the
caller.

<!-- example: examples/audio_linux_first.cpp#start -->
```cpp
vtr::audio_linux::output endpoint;
const auto opened =
    endpoint.open({.sample_rate = 48'000, .channels = 2, .preferred_frames_per_callback = 480});
if (!opened) {
  std::puts(opened.error() == vtr::audio_output::open_outcome::no_device ? "no device"
                                                                         : "unsupported format");
  return 0;
}
endpoint.start({.context = nullptr, .render = silence});
const auto stopped = endpoint.stop(vtr::audio_output::stop_mode::discard, vtr::time::seconds(1));
std::printf("opened %u Hz, %u channels; stop %u\n", opened->sample_rate, opened->channels,
            static_cast<unsigned>(stopped));
```

## When it goes wrong

No default endpoint and unsupported exact format are ordinary `open` outcomes. Other ALSA
open/start/device errors throw `vtr::io_failure`; invalid requests throw
`vtr::invalid_argument`, and wrong lifecycle state throws `vtr::state_conflict`. A drain
timeout drops queued output and returns `timed_out`. Device loss stops callbacks and is
reported by `stats()` and `stop()`.

## Testing your program

The component test points ALSA's configured default at the `null` PCM plugin. This checks
open, callback progress and shutdown without a soundcard; it does not exercise physical
playback or a listener's hearing.

<!-- example: examples/audio_linux_first.cpp#start -->
```cpp
vtr::audio_linux::output endpoint;
const auto opened =
    endpoint.open({.sample_rate = 48'000, .channels = 2, .preferred_frames_per_callback = 480});
if (!opened) {
  std::puts(opened.error() == vtr::audio_output::open_outcome::no_device ? "no device"
                                                                         : "unsupported format");
  return 0;
}
endpoint.start({.context = nullptr, .render = silence});
const auto stopped = endpoint.stop(vtr::audio_output::stop_mode::discard, vtr::time::seconds(1));
std::printf("opened %u Hz, %u channels; stop %u\n", opened->sample_rate, opened->channels,
            static_cast<unsigned>(stopped));
```

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The Linux backend has passed its configured null-endpoint probe. There is no physical
soundcard in this environment, so playback and listening remain unproved. Drain timeout and
endpoint-loss recovery are covered by the portable deterministic model, not injected into
the ALSA plugin.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `endpoint.stop(vtr::audio_output::stop_mode::discard, vtr::time::seconds(1))` breaks 4:
  the backend has no fault-injectable ALSA model for a blocked drain or unplug. Wanted: a
  platform driver model that injects each wait and recovery failure.
