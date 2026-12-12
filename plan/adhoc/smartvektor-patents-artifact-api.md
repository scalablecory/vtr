# Artifact work: API and acceptance review

- Document type: pre-implementation API / acceptance review
- Date: 2026-12-12
- Baseline: `c36ec58e`
- Owning plan: [smartvektor-patents](smartvektor-patents.md)
- Execution authorized by the owner: "okay, execute your plan now."

The first deliverable is an independent calibrated offline artifact harness and
baseline. Runtime changes follow measured problems and this API review. Keep
measurement/engineering budgets separate from perceptual approval. Optional
protection/lookahead/oversampling requires measured justification, not automatic
inclusion. No acceptance domain may be silently narrowed to make tests pass.

## Bypass / re-enable

Compare current frozen histories with a tracking policy. Proposed band config
`bypass_mode { track, freeze }`, with tracking the candidate safe default if the
baseline demonstrates stale-state artifacts. Selected tracking nodes continue
band/envelope/sustain/relief histories at zero amount; output is still the exact
input, and amount/punch ramps advance. Freeze remains an explicit CPU-saving
policy with measured re-enable consequences. Ratio-one/range-zero structural
identity paths may freeze; changing those settings requires a rebind/transition.
Unselected effects remain free; global zero-strength currently skips all wet
processing and has no live setter. This change must not imply otherwise.

Unknown enum values fail validation. Reset/rebind, invalid input, sticky faults
and group geometry retain their existing contracts. Tracking may report internal
invalid-state/overflow faults even at zero amount; it does not silently tolerate
corrupted state. Queries still cover every variable buffer, with no allocation.

## Structural transition component

Proposed independent `audio-transition` package wraps two caller-owned streaming
banks, initially `audio_process::basic_cascade<Stage, double>`. Add a defaulted
output sample type to that class: existing float output API/fields/behavior stays
unchanged; selected double output allows mixing before a single float32 conversion.
The public `process` method remains non-template for each instantiated bank, so
array-to-span calls continue working. Double input/output aliasing is rejected;
same-buffer float processing keeps its existing meaning.

Concrete caller sketch (all results must be checked in the compiled example):

```
using bank = audio_process::basic_cascade<contour::dynamics_stage, double>;
bank a, b; // caller separately binds plans, states and nodes
audio_transition::processor<bank> stream;
auto need = audio_transition::requirements(channels);
stream.bind(a, channels, {.source = source_scratch, .target = target_scratch});
auto admission = stream.transition_to(b, {.fade_frames = 480, .warmup_frames = 240});
auto progress = stream.process(input_window, output_window, frame_budget);
auto* active = stream.active_bank(); // plan/storage lifetime authority
```

Bind validates before mutation and preserves the already-excited source. Extra
scratch is two C-double frame buffers, queried with checked byte arithmetic.
Plans/state remain owned by the caller. Neither bank may be processed/reset/
rebound/moved while borrowed; serialized live amount/punch setters remain allowed.
Only source is borrowed when idle. Candidate preparation/bind happens externally
before admission; target is borrowed only after acceptance and reset then.

Admission checks ready state/channels, frame counts, storage and symmetric bank/
workspace/object conflicts. Add passive alias/conflict/channel queries to the
underlying banks; serial stages support cross-bank conflict queries. Busy requests
are rejected without mutation. Fade requires at least two frames; warm-up plus
fade count is checked against overflow. Warm-up processes both banks but publishes
only the source. Fade endpoints use exact source/target output, interior weights
sum to one. Target becomes active only after successful final-frame publication;
the old bank/plan borrow ends then. No complete-stream dependency or added buffering
latency: warm-up is admission-to-change time, not an audio delay.

An equivalent-configuration request is a no-op when built-in banks can establish
coefficient/gain/control/map equivalence and no control ramp is pending. It keeps
the existing active bank/plan, releases candidate immediately, and reports
`unchanged` explicitly. It does not pretend to adopt a new plan while retaining
the old pointer. Unsupported custom-stage equivalence conservatively returns false.
Two independently cold banks cannot promise identical-history unity by crossfade
alone; test this case explicitly.

Progress counts whole admitted/committed frames. Input preflight precedes state
changes; arithmetic may advance either bank but publishes no partial output
frame. Failures are sticky and retain base/stage/which-bank cause by value. Reset
cancels the target borrow, resets only the current active bank and clears wrapper
fault/timeline; unbind releases all borrows without processing/reset. Cancellation
preserves the source histories and releases target; specify behavior during warm-up
and during a fade. Output remains float32, allows finite headroom beyond unity,
and rejects numeric overrange; no silent limiting/normalization.

## Metering / headroom

Start with independent `audio-meter` streaming per-channel sample peak, signed
mean/DC, RMS, count and over-unity count using caller-owned state. All inputs in
a frame are checked before updating any channel; counts cannot wrap; stable
scaled accumulation must avoid squaring overflow for valid float32 values and
long streams. Meter errors are explicit and not hidden by protection. No audio
mutation, allocation, clock or latent input dependency. Query typed state counts.
Reconstructed between-sample peaks initially use an independently converged
offline reference, with its error reported; do not label a sample meter true-peak.
Runtime interpolation, if needed, is a separately shippable primitive with queried
history/latency. Reporting peak/headroom recommendations never silently applies gain.

## Evidence / provisional budgets

Calibrate identity, known linear filters, known harmonics, coherent/noncoherent
tone analysis and reconstruction convergence. Store actual float32 input, double
intermediates, output, controls and parameter/seed provenance. Separate matched
linear response and high-rate model changes from aliasing. Store minimized worst
cases and objective test budgets before tuning. Re-enable comparison uses a fully
tracked reference; transition checks include equal-configuration exact identity,
endpoint exactness, cancellation, busy/failed admission, phase/peak behavior and
window/event invariance. Review the baseline before selecting final budgets or
adding optional signal-processing features.

Independent review pending; no runtime changes yet.
