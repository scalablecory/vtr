# audio-dynamics

Status: experimental (0.1.0).

Target `vtr::audio-dynamics`, include `<vtr/audio_dynamics/band.hpp>`.

Untrusted input: none
Footprint gate: `audio-dynamics_footprint`

Caller-backed feedforward dynamic band. It composes normalized fixed-pole
bandpass preparation, power estimation and gain-curve primitives, independently
of Contour or file I/O. `prepare(rate, config)` returns an immutable prepared
plan; `valid(config)` checks rate-independent controls.

Prepared plans expose `sample_rate()`. Passive `ready`, `same_configuration` and
rights-aware `conflicts_region` support structural transitions without resetting
excited histories. Effective configuration compares every prepared setting/rate,
actual settled live controls, bypass policy and group mapping; pending ramps
prevent equivalence. Histories are deliberately not configuration.

For each linked group, mean channel power drives fast/body estimates. Their
relative dB level supplies bounded onset relief of a soft-knee sustained cut.
A smoothed dB gain weights the band: `out = in + (gain-1)*band(in)`.
This changes the selected band with no moving filter poles. Amount, punch
preservation and range bound the reduction; positive attack boost is not offered.
At gain one the original sample is returned directly.

`control.hpp` independently exposes `controller_config`, immutable `control_plan`
and pure `controller::evaluate(plan,state,mean_power,controls)`. It has no audio
filter dependency. Sustained cut and onset relief have separate smoothing times;
relief cannot exceed the current cut, so the combined dynamic gain stays nonpositive.
`prepare.hpp`, `workspace.hpp` and `processor.hpp` separate preparation, layout/
storage and execution; `band.hpp` includes the complete band API.

## Files

- `include/vtr/audio_dynamics/band.hpp`: the complete band API (includes the others).
- `include/vtr/audio_dynamics/control.hpp`: `controls`, `controller_config`,
  `control_plan`, `controller`; no audio filter dependency.
- `include/vtr/audio_dynamics/prepare.hpp`: `config`, `prepared`, `prepare` and `valid`.
- `include/vtr/audio_dynamics/workspace.hpp`: `link_layout`, `group_geometry`,
  `workspace_view`: caller-backed layout and storage.
- `include/vtr/audio_dynamics/processor.hpp`: `processor`, the execution over a
  prepared plan and a workspace.

## Ownership

`requirements(channels, groups=1)` queries typed band/control state, cold group
geometry and scratch counts, checked byte arithmetic and alignment constants.
`processor::bind(plan, link_layout, workspace_view)` accepts named views:
`band_states`, `controls`, `links`, `bands`, `energy`. The layout supplies channel/
group counts and an optional immutable map. Every channel must belong to a
nonempty group; an empty map means one all-channel group. Capacity spans are
trimmed to the queried counts. Plan/map and exclusive workspace stay alive until
unbind. Geometry is initialized once on successful bind and then treated immutable.

All setup checks precede reset. Bind rejects overlaps among the processor object,
plan, map, geometry, state and scratch; failed rebind preserves an excited binding
and pending control ramp. The caller must not mutate borrowed views. `reset`
clears histories, preserves geometry and restores both current/target controls to
prepared initial settings. `unbind` releases borrows. The processor cannot be
copied/moved. Synchronous: no in-flight work after return. During a composition
borrow only read-only queries and `set_controls` are allowed on individual nodes;
processing/reset/rebind/unbind must be coordinated by the composition owner.
Bind validation is worst-case O(C*G) for nonempty-group coverage; per-frame work
is O(C+G). There is no hidden temporary count allocation during validation.

`set_controls({amount,punch_preserve})` validates [0,1] targets without resetting
history. `control_seconds` defaults to 0.01 s. A changed target ramps from current
values over exactly `ceil(rate*control_seconds)` admitted frames (minimum one,
maximum UINT32_MAX); the final step assigns exact endpoints. Same-target updates
do not restart the ramp. Rejected input, zero budgets and backpressure do not
advance it. Punch-only updates finish even when amount is zero. Structural
coefficient/curve/timing/map changes still require preparation/rebind.

## Limits and frames

`processor::process(span<double>)` takes exactly one interleaved binary64 frame
and commits its samples together. One input/output frame suffices; no lookahead
buffer or full-stream dependency. Nonfinite input is rejected before state
changes. Arithmetic failure can advance admitted state but leaves frame samples
untouched; failure is sticky until reset/rebind. Faults name code/channel/group.

One two-double section state per channel; group control state is five doubles.
Separate cold geometry is one membership count and one normalization weight per
group, with actual target padding queried by `sizeof`.
Scratch is C band doubles and G energy/gain doubles. The processor and prepared
objects are caller-owned fixed-size objects outside those spans. No allocation,
exceptions, coroutines, OS APIs, global mutable state or floating-point mode change.

Frequency is finite, positive and below Nyquist; Q positive. Amount/punch are
[0,1], fast/body/engage/recovery/relief/control times positive and body slower than fast. Floor
is -600..0 dB, threshold -600..600 dB, knee/range 0..120 dB, ratio at least one,
onset threshold nonnegative and width positive. Representation limits can still
reject preparation. Rate is positive finite; consumers may impose narrower
external sample-rate limits. Invalid power arithmetic returns overflow.

The level convention is per-channel mean square: constant unit amplitude is
0 dBFS and a full-scale sine is -3.0103 dBFS. The floor suppresses control action,
without gating audio. Amount zero is exact dry output; default `bypass_mode::track`
keeps band and controller histories warm to prevent stale-history re-enable
transients. Explicit `bypass_mode::freeze` skips that work at zero amount, with
measured re-enable consequences. Range zero and ratio one are structural identity
paths that freeze unused histories. These paths set reported gain to zero and keep
control ramps advancing; input/view validation remains active.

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

`dynamics_test` covers rates and controls, storage and map failures, center gain,
stereo, onset relief, reset and the sticky faults; `dynamics_control_test` checks the
control path against an independent long-double oracle. The Contour WAV simulation adds a
long-double full-frame reference and allocation-watched cross-component runs. Example
`dynamics_example`; benchmark `dynamics_bench` (active stereo), 281.6 ns a linked
stereo frame (2026-12-16, i7-4810MQ, linux-clang, under the lock at load 0.99 to 1.14). Full-band modulation antialiasing is not
provided (strong folding at extreme near-Nyquist settings is measured, an open gap).
Per-test evidence, the reports with the measurements, and the composition specs that
hold this library's mutations are in `tests/README.md`.
