# audio-output: present audio on a client

A client mixer has blocks ready, and needs to hand them to a hosted device without
allocating or locking on the callback thread. `audio-output` gives the mixer an exact rate
and channel contract, a bounded callback span, and an explicit stop result. Without it, a
client can call its platform audio API directly when only one platform is involved.

## A first program

This program fills one stereo block through the deterministic backend, which runs without a
sound device.

<!-- example: examples/audio_output_first.cpp -->
```cpp
#include <array>
#include <cstdio>
#include <vtr/audio_output/testing/simulated_output.hpp>

void silence(void*, std::span<float> samples) noexcept {
  for (float& sample : samples)
    sample = 0.0F;
}

int main() {
  vtr::audio_output::testing::simulated_output endpoint;
  const auto opened =
      endpoint.open({.sample_rate = 48'000, .channels = 2, .preferred_frames_per_callback = 128});
  if (!opened)
    return 1;
  endpoint.start({.context = nullptr, .render = silence});
  std::array<float, 64> block{};
  endpoint.render(block);
  const auto stopped = endpoint.stop(vtr::audio_output::stop_mode::discard, vtr::time::seconds(1));
  std::printf("%u Hz, %u channels, %llu frames, stop %u\n", opened->sample_rate, opened->channels,
              static_cast<unsigned long long>(endpoint.stats().frames_rendered),
              static_cast<unsigned>(stopped));
}
```

<!-- output: examples/audio_output_first.out -->
```text
48000 Hz, 2 channels, 32 frames, stop 1
```

The block has 32 whole frames; the callback can receive other positive block sizes up to
the negotiated maximum. The simulator makes the contract easy to try without a device.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Handle a missing device

Keep the rest of the client running when no output endpoint is available. `open` returns
`no_device` as an ordinary outcome.

<!-- example: examples/audio_output_missing.cpp -->
```cpp
#include <cstdio>
#include <vtr/audio_output/testing/simulated_output.hpp>

int main() {
  vtr::audio_output::testing::simulated_output endpoint({.available = false});
  const auto opened = endpoint.open({});
  if (!opened && opened.error() == vtr::audio_output::open_outcome::no_device) {
    std::puts("No output device; keep mixing until one is available.");
    return 0;
  }
  return 1;
}
```

<!-- output: examples/audio_output_missing.out -->
```text
No output device; keep mixing until one is available.
```

This example uses the simulator with its endpoint disabled; a real backend reports the same
contract outcome when the default endpoint is absent.

## When it goes wrong

Opening without a device or with an unsupported format returns an `open_outcome`. Invalid
requests throw `vtr::invalid_argument`, lifecycle mistakes throw `vtr::state_conflict`, and
endpoint failures throw `vtr::io_failure`; each carries an `audio-output` error code. Stop
from a callback returns `called_from_callback`; ask a control thread to finish the stop.

<!-- example: examples/audio_output_missing.cpp#no_device -->
```cpp
if (!opened && opened.error() == vtr::audio_output::open_outcome::no_device) {
  std::puts("No output device; keep mixing until one is available.");
  return 0;
}
```

## Testing your program

The same callback contract can be exercised without the host audio service by substituting
the deterministic backend. It accepts caller-driven blocks and injects missing device,
unsupported format, open/start failure, drain timeout, discard and endpoint loss.

<!-- example: examples/audio_output_first.cpp#backend -->
```cpp
vtr::audio_output::testing::simulated_output endpoint;
```

`audio_output_test` checks those paths. The ALSA test uses the null PCM endpoint and checks
the real backend thread, but it does not prove physical playback or listening.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The portable contract and Linux ALSA path are tested, including a null endpoint probe. A
physical device and listener have not validated playback; the Windows backend and device
testing are tracked separately.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::array<float, 64> block{}` breaks 1: the simulator example needs a fixed buffer solely
  to drive one block; a client gets its blocks from the backend. Wanted: a callback driven by
  the real endpoint, shown only after physical playback is available.
