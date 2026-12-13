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

Long-double references across float32 maximum/subnormal values, cancellation,
independent stereo counts, atomic bad-channel rejection, corrupted state, aliasing,
counter exhaustion, reset and failed rebind. Artifact API review ART-API-R6.
The full library gate passes GCC, optimized Clang, ASan/UBSan, four freestanding
links, lint, dependencies, standalone and release checks. Independent review
ART-RUN-R2 exposed contradictory caller-state validation; its failing-first test
now passes. Allocation/FMA, WAV observer/CLI and mutation evidence lives in the
[artifact report](../../../research/projects/contour/artifact-validation.md).
Benchmark timing awaits a quiet machine; no CPU baseline claimed.
