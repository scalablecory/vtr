# Windows audio output

Status: experimental (0.1.0). Decision 0296.

Names: target `vtr::audio-windows`, include `<vtr/audio_output/windows.hpp>`, namespace
`vtr::audio_output::windows`.

`vtr::audio_output::windows::output` opens the default Windows render endpoint with
WASAPI shared mode and event driven buffering. The requested sample rate and channel
count must match the endpoint's float32 mix format exactly. This backend does not
resample, remap channels, or convert sample formats. `preferred_frames_per_callback`
is advisory; each render callback receives the current writable region, which may
vary and never exceeds the reported endpoint buffer size.

The endpoint and render service are created and used on one private MTA thread. The
callback runs on that thread after a render event. It must fill the full span, avoid
allocation and locking, and return within the block's playback time. Endpoint removal
and default-render-endpoint changes are reported as device loss. Windows does not
provide a portable, reliable shared-mode xrun counter here, so `xrun_count_supported`
is false. `stop(drain, timeout)` waits for queued frames up to the timeout; when it
expires the queued output is reset and the result is `timed_out`. `stop(discard, ...)`
resets queued output immediately.

Untrusted input: none (the backend consumes its caller's audio callback, not peer data)

The format helper and endpoint lifecycle model tests are deterministic and need no
audio device. The lifecycle model is an independent contract model; it does not inject
faults into the production backend and cannot catch regressions in its internal paths.
The live backend requires Windows and a default render endpoint; this component's tests
do not claim physical-device coverage when run elsewhere.

Footprint gate: none (hosted on Windows; no Linux preset has a Windows symbol table)

## Files

- `include/vtr/audio_output/windows.hpp`: Windows endpoint declaration.
- `src/windows.hpp`: COM and endpoint notification interfaces.
- `src/output.cpp`: WASAPI activation, rendering, notification and shutdown.
- `tests/audio_windows_test.cpp`: format and deterministic lifecycle model tests.
- `examples/audio_windows_first.cpp`: first hosted playback example.
- `benchmarks/audio_windows_bench.cpp`: callback accounting benchmark.

## Ownership, cancellation, allocation

The callback context remains caller-owned through `stop()`. The backend owns its WASAPI
objects and worker thread. The caller callback allocates nothing and must finish within the
provided block's playback time; stop joins the callback before returning a terminal result.

## Not supported

Exclusive mode, endpoint selection, format conversion, resampling, capture and xrun counts.

## Verification

The component tests cover float-format matching and a deterministic lifecycle contract model.
MinGW syntax and static-library builds are separate cross-compilation evidence; they do not
exercise a Windows device or COM runtime.
