# audio-linux

Status: experimental (0.1.0). Decision 0295. [Usage guide](USAGE.md).

Names: target `vtr::audio-linux`, include `<vtr/audio_linux/...>`, namespace
`vtr::audio_linux`.

Linux implementation of VTR's hosted audio-output contract, using the ALSA default playback
endpoint. It requests exact rate, channels and interleaved float32 samples. The negotiated
period bounds the single callback block. ALSA work and the callback run on one endpoint
thread; stop joins it before returning. Xruns are counted when ALSA reports them.

## Ownership, cancellation, allocation

The caller owns callback context until stop completes. The backend allocates the negotiated
sample block before starting. The callback must not allocate, lock, block or log. Stop
prevents subsequent callbacks and joins the callback in flight. Its timeout applies to ALSA
wait and drain operations; it cannot interrupt a callback already running. Discard drops the
queued samples. Drain waits for queued samples until the supplied deadline, then drops them
and returns timed out. ALSA endpoint loss stops callbacks and returns device_lost.

## Limits and frames

This component requires ALSA development headers and library. Link `vtr::audio-linux` and
include `<vtr/audio_linux/output.hpp>`. `open` uses ALSA's configured `default`; no device
selection API is provided. Device absence and unsupported exact format are ordinary open
outcomes. Other open, start and device errors use the `audio-output` VTR error domain.

## Known hazards

The null PCM plugin accepts samples without a listener. Its test cannot show that a physical
device plays or that audio sounds correct. The ALSA integration probe verifies only successful
open/start/callback/stop on the null plugin; it does not inject ALSA open/start failures,
device removal, or a timed-out/blocked drain. The deterministic portable model covers open,
start, loss during drain, timeout and discard outcomes, but it does not exercise ALSA recovery
calls.

## Not supported

Capture, device enumeration or selection, mixing, resampling, asynchronous configuration
changes, and physical playback claims based on a null PCM test.

Untrusted input: none.

Footprint gate: `audio_linux_test`.

## Verification

`audio_linux_test` probes the configured default endpoint and checks callback progress and
stop. Without an ALSA null plugin, the probe is unavailable; a successful run is not evidence
of soundcard playback or listening. Portable deterministic lifecycle cases live in
`libraries/media/audio-output/tests`.

## Benchmarks

`audio_linux_bench` reports callback and frame counts over one second. It is a smoke test on
the null endpoint, not a throughput baseline for a physical device.
