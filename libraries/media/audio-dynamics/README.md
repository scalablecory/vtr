# audio-dynamics

Status: experimental (0.1.0).

Target `vtr::audio-dynamics`, include `<vtr/audio_dynamics/band.hpp>`.

Untrusted input: none
Footprint gate: `audio-dynamics_footprint`

Caller-backed feedforward dynamic band. It composes normalized fixed-pole
bandpass preparation, power estimation and gain-curve primitives, independently
of Contour or file I/O. `prepare(rate, config)` returns an immutable prepared
plan; `valid(config)` checks rate-independent controls.

For each linked group, mean channel power drives fast/body estimates. Their
relative dB level supplies bounded onset relief of a soft-knee sustained cut.
A smoothed dB gain weights the band: `out = in + (gain-1)*band(in)`.
This changes the selected band with no moving filter poles. Amount, punch
preservation and range bound the reduction; positive attack boost is not offered.
At gain one the original sample is returned directly.

## Ownership

`requirements(channels, groups=1)` queries typed band state, group state and
scratch counts, checked byte arithmetic and alignment constants. `processor::bind`
borrows the immutable plan and optional immutable group map, and exclusive caller
state/scratch. Every channel must belong to a nonempty group; an empty map means
one group containing all channels. Pass exactly the selected group-state count,
rather than an oversized capacity span. Views must remain alive until unbind.

All setup checks precede reset. Bind rejects overlaps among plan, map, band
state, groups and scratch. Successful bind initializes group geometry and state.
The caller must not mutate borrowed maps/plans, group membership counts or state
during processing. `reset` clears histories while preserving membership counts;
`unbind` releases borrows. Synchronous: no in-flight work after return.

## Limits and frames

`processor::process(span<double>)` takes exactly one interleaved binary64 frame
and commits its samples together. One input/output frame suffices; no lookahead
buffer or full-stream dependency. Nonfinite input is rejected before state
changes. Arithmetic failure can advance admitted state but leaves frame samples
untouched; failure is sticky until reset/rebind. Faults name code/channel/group.

One two-double section state per channel; group state is three doubles plus a
cold `size_t` membership count, with actual padding queried by `sizeof`.
Scratch is C band doubles and G energy/gain doubles. The processor and prepared
objects are caller-owned fixed-size objects outside those spans. No allocation,
exceptions, coroutines, OS APIs, global mutable state or floating-point mode change.

Frequency is finite, positive and below Nyquist; Q positive. Amount/punch are
[0,1], fast/body/engage/recovery times positive and body slower than fast. Floor
is -600..0 dB, threshold -600..600 dB, knee/range 0..120 dB, ratio at least one,
onset threshold nonnegative and width positive. Representation limits can still
reject preparation. Rate is positive finite; consumers may impose narrower
external sample-rate limits. Invalid power arithmetic returns overflow.

The level convention is per-channel mean square: constant unit amplitude is
0 dBFS and a full-scale sine is -3.0103 dBFS. The floor suppresses control action,
without gating audio. Amount zero, range zero and ratio one are identity paths
that freeze unused dynamic state; input/view validation remains active.

## Known hazards

Detector ripple and gain modulation create harmonics/IMD. Gain never exceeds
unity, but dynamic multiplication/filter state is not a sample-peak guarantee.
The processor is not a limiter or instrument separator. Causal recovery cannot
guarantee preserved attacks over preexisting reduction. Reset is a history reset,
not a click-free transition. IEEE nearest rounding/gradual underflow are assumed.

## Not supported

Positive attack boost, lookahead, live plan/map replacement, instrument separation,
I/O, resampling and automatic loudness normalization.

## Verification

`dynamics_test` covers rates/controls, exhausted/aliased storage and map failures,
excited failed rebind, sustained analytic center gain, opposite-polarity stereo,
onset relief, separate groups, silence/reset and sticky/overflow/bypass faults.
The Contour WAV simulation adds an independent long-double full-frame reference;
the native cross-component tests watch C/C++ allocations and compare exact output
and histories across moving windows, backpressure and zero budgets.
Standalone example: `dynamics_example`. Benchmark: `dynamics_bench` (active stereo).
Artifact measurements, FMA/mutation/fuzz/profile/freestanding/standalone/review
results and pending quiet timing baseline are in the owning
[plan](../../../plan/adhoc/smartvektor-patents.md).
The [implementation report](../../../research/projects/contour/bass-dynamics-implementation.md)
records measured harmonic/IMD/DC products and their limited test conditions;
these are characterization, not claims of perceptual transparency.
The 2026-12-12 first-baseline guard refused at load 15.03 (limit 1.00) on an
Intel Core i7-4810MQ; no timing was taken.
