# audio-meter

Status: experimental (0.1.0).

Untrusted input: none
Footprint gate: `audio-meter_footprint`

## Ownership

Independent float32 streaming sample peak, signed DC, RMS, sample count and
over-unity count. Include `vtr/audio_meter/meter.hpp`; link `vtr::audio-meter`.
Query `requirements(channels)`, supply that many `channel_state` objects, and
`bind`. Feed exactly one interleaved frame to `process`; `read(channel)` returns
cumulative metrics. Bind/reset clear state, unbind releases it. Processing errors
are explicit, nonsticky and leave every channel unchanged. A later valid frame
can proceed. State and processor are exclusively owned by the caller while bound.

## Limits and frames

No allocation, audio storage, lookahead, I/O, coroutines or runtime sample-rate
dependency. Caller state is checked before every frame. Queries check byte
overflow. Counts are uint64; reaching UINT64_MAX rejects the next frame before
mutation. Inputs may exceed unity up to finite FLT_MAX. Values are promoted to
double before squaring; even FLT_MAX squared times UINT64_MAX fits double.
Neumaier compensated sums reduce cancellation error. RMS relative error and DC
absolute error normalized by peak are tested to 2e-12 against long double;
these are numerical budgets, not claims about perceived loudness.

## Known hazards

Sample peak may miss a larger reconstructed between-sample peak. These metrics
do not ensure downstream headroom. They never modify the signal. Caller state
must not be concurrently changed or aliased by audio or other processors.
Validation rejects inconsistent finite bounds, nonfinite values and exhausted
counts; it cannot establish the provenance of arbitrary externally forged state.

## Not supported

Loudness weighting, BS.1770 conformance, true-peak interpolation, limiting,
automatic gain, integer sample decoding, asynchronous cancellation.

## Verification

`audio_meter_test` checks against long-double references across float32 extremes,
cancellation, stereo counts, bad-channel rejection, corrupted state, aliasing, counter
exhaustion, reset and a failed rebind. Benchmark `audio_meter_bench`, 46.2 ns a
stereo float32 frame (2026-12-16, i7-4810MQ, linux-clang, under the lock at load 0.99 to
1.14). Per-test evidence, the gates, and
the composition spec that holds this library's mutations are in `tests/README.md`.
