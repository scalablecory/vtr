# Contour API review before the next implementation

- Document type: API review / component contract
- Date: 2026-12-12
- Author: Codex
- Baseline: `61e30f20`
- Owning plan: [smartvektor-patents](smartvektor-patents.md)
- Scope: owner-authorized follow-through on the dated self-review, including
  behavior, organization and composition. Review the public contract and a
  two-stage caller before editing runtime code. Record review findings below.

## Responsibilities and ownership

| Object | Purpose | Ownership / lifetime | Reset / updates |
| --- | --- | --- | --- |
| `controller_config` / band `config` | User settings; band adds frequency/Q | Ordinary caller values | Used to prepare; no live mutation |
| `control_plan` / band `prepared` | Validated immutable control/filter coefficients | Caller-owned, borrowed by processor | Structural changes require preparation/rebind |
| `link_layout` | Channel/group count and optional channel-to-group map | Descriptor copied; map borrowed immutable | Fixed while bound |
| `group_geometry` | Membership and normalization weight | Caller storage initialized on successful bind, then borrowed immutable | Preserved by reset |
| `group_state` | Envelope, sustain/relief gain, ramped amount/punch | Caller mutable storage, exclusive while bound | Reset to initial controls and zero histories |
| `workspace_view` | Named band-state, control-state, geometry and scratch views | Caller-owned, exclusive borrows while bound | No hidden allocations |
| `controls` | Target amount/punch, both [0,1] | Copied by `set_controls` | Bounded linear ramp; advances only on admitted frames |
| Selected-stage progress | Base failure plus typed component detail | Returned by value, no allocation | Sticky until reset/rebind |

Split audio-dynamics headers into control preparation/evaluation, band preparation,
workspace/layout and processor; keep `band.hpp` as the public umbrella. The power
controller must be usable independently of audio filtering. Reuse a core memory
overlap utility, and precompute compression constants in gain-curve.

## Caller example to exercise the contract

This is proposed API notation, not a claim that these calls compile yet. Convert
it into a compiled example/test after reviewing the interface.

```cpp
auto low = audio_dynamics::prepare(rate, low_config);
auto body = audio_dynamics::prepare(rate, body_config);
auto need = audio_dynamics::requirements(2, 1);
// Caller allocates two disjoint workspaces using the queried typed counts.
audio_dynamics::processor a, b;
a.bind(*low, {.channels = 2}, low_workspace);
b.bind(*body, {.channels = 2}, body_workspace);
audio_process::serial_stage<contour::dynamics_stage, 2> wet{
    std::array{contour::dynamics_stage{&a}, contour::dynamics_stage{&b}}};
audio_process::basic_cascade<decltype(wet)> filter;
filter.bind(eq, 2, eq_workspace, strength, output_gain, wet);
a.set_controls({.amount = .6, .punch_preserve = .8});
auto progress = filter.process(input_window, output_window, frame_budget);
// Advance windows by returned frame counts. On failure inspect progress.detail
// and progress.stage_detail: failing stage index and original channel/group/code.
```

All calls above need checked results in the runnable example. Plans, maps,
processors and all workspace must outlive the bound cascade. Stage wrappers own
no processors. Same immutable plan/map may be shared; writable storage may not.
Composition bind rejects conflicts between stages before reset. The node's
prepared plan/map/state/workspace must also be disjoint from its processor object.

One frame of interleaved float32 input/output remains sufficient; intermediate
frames are binary64. No lookahead/whole-stream dependency. Selected serial stages
run on frame scratch, and only the cascade publishes output. A stage failure may
advance earlier stages and admitted histories, but publishes no partial frame.
Zero-progress calls advance no state/ramp. Global strength zero skips all wet work.
The unselected default retains no selected-stage fields or detailed-error payload.

## Behavior decisions to test

1. Smooth the sustained cut with engage/recover constants. Independently smooth
   onset relief with relief-rise/relief-fall constants; clamp relief to the current
   sustained cut so total dynamic gain never becomes positive. This is causal
   relief, not guaranteed preservation of an attack already underway.
2. Amount/punch updates use a finite bounded ramp with exact endpoints; changes do
   not reset histories. Invalid targets leave the old target/state untouched.
   Structural filter/curve/timing/map changes require rebind and are explicitly
   not a click-free operation. Full coefficient-crossfade machinery remains a
   separate existing library facility, not silently added to every dynamic band.
3. Amount zero after its ramp is exact identity and freezes unused wet state;
   ratio one/range zero are identity paths. A ramp from zero resumes from frozen
   history; callers may explicitly reset when they want new history.
4. The example file app remains a single optional dynamic band. Its parsing,
   preparation and I/O orchestration become separate headers. Preserve the base
   error category and attach typed filter/dynamics faults at the application
   boundary, including binding failures; print the detail before the local node
   dies. All default static output and existing text keys stay valid.
5. Compare a long-double control oracle, closely spaced bursts over held bass,
   asymmetric stereo, level changes/silence, state-preserving target updates,
   two-stage failure/backpressure/aliasing and allocation watches. Rerun measured
   harmonic/IMD/DC probes; report scope and differences without a preferred-voice
   claim. Prepare-time arithmetic changes must preserve documented curve bounds.

## Review and implementation sequence

1. Independently challenge this contract and caller example; record findings
   before runtime edits and resolve API ambiguities here.
2. Implement the reviewed interfaces and compile the two-stage example early.
3. Add independent numerical, resource/lifecycle and composed failure tests;
   migrate in-tree callers and retained mutation recipes deliberately.
4. Run host/sanitizer/FMA, freestanding/runtime/standalone/footprint gates, parser
   fuzzing, meaningful mutations and fresh code review; commit with the plan.
5. Attempt guarded performance measurements only after owned build jobs exit.
   Keep calibration/listening and unavailable quiet-baseline limits explicit.

## Review findings

Pending independent API review. No runtime source changed for this proposal.
