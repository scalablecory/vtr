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
before admission; target is borrowed only after acceptance. Admission preserves
its bound state and pending controls; callers choose cold binding or prewarming.
Neither bank is reset by admission (ART-API-R2).

Admission checks recursively healthy/ready state/channels, frame counts, storage and symmetric bank/
workspace/object conflicts. Add passive alias/conflict/channel queries to the
underlying banks; serial stages support cross-bank conflict queries. Busy requests
are rejected without mutation. Fade requires at least two frames; warm-up plus
fade count is checked against overflow. Warm-up processes both banks but publishes
only the source. Fade endpoints use exact source/target output, interior weights
sum to one. Target becomes active only after successful final-frame publication;
the old bank/plan borrow ends then. No complete-stream dependency or added buffering
latency: warm-up is admission-to-change time, not an audio delay.

An equivalent-configuration request is a no-op when built-in banks can establish
coefficient/gain/settled-live-control/map/bypass-policy equivalence and no control
ramp is pending in either bank. Histories are deliberately excluded. It keeps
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
preserves source histories. During warm-up or before any interior fade weight is
published, cancel releases target immediately. After an interior weight is
published, cancel(N>=2) reverses from that last published weight to exact source
over N frames, processing both banks and retaining target until zero is published.
Repeated cancellation is busy. A sticky failure makes cancel fail too; reset is
the explicit discontinuity/recovery operation (ART-API-R1). Output remains float32, allows finite headroom beyond unity,
and rejects numeric overrange; no silent limiting/normalization.

## Metering / headroom

Start with independent `audio-meter` streaming per-channel sample peak, signed
mean/DC, RMS, count and over-unity count using caller-owned state. All inputs in
a frame are checked before updating any channel; counts cannot wrap. Promote to
double before squaring, and use Neumaier sums for values and squares: even
FLT_MAX squared times UINT64_MAX fits double. Reject corrupted caller state and
count overflow before mutating any channel. Errors are nonsticky explicit results.
RMS relative error and signed-mean absolute error divided by sample peak must
each be <=2e-12 against long-double references; zero-count/zero-peak readings are
zero. Reported count/over-unity count are exact (ART-API-R6). No audio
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

Double-output banks admit any finite double and defer float-range checks to the
final float publisher. Their non-template process signature preserves existing
array-to-span calls. Default float banks retain their existing range checks and
layout. Pointer-range comparisons are byte-based across sample types (ART-API-R4).
Readiness recurses through selected stages; generic stages must expose readiness,
aliasing and cross-bank conflict predicates or fail closed when used in transitions
(ART-API-R3/R5). Existing ordinary cascade stage contracts stay compatible.

Independent review: [ART-API-R1..R7](../reviews/2026-12-12-contour-artifact-api.md).
R1..R6 contracts are resolved above; implementation now has affected-library
gates and independent runtime review with repaired dispositions ART-RUN-R1..R3.
The [artifact report](../../research/projects/contour/artifact-validation.md)
records numerical/lifecycle evidence and its remaining quality limits. R7's
ordering requirement is met: `9a7988e2` freezes baseline/budgets-v1 before the
bypass implementation at `a685ffd5`. Version 2 explicitly corrects analyzer
qualification without raising the hard/numerical/output-regression limits.

WAV integration: a compile-selected synchronous observer receives each processed
float32 block before sample encoding. The default observer compiles away; app
workspace and portable processing stay unchanged. An explicit CLI `--meter`
selects a caller-backed meter and reports per-channel pre-encoding sample peak,
DC, RMS/count/over-unity plus a sample-peak gain recommendation. It never changes
gain or implies reconstructed-peak protection. Observer failures preserve typed
meter cause in caller-owned observer status and return a named observer origin;
no report is printed for failed/truncated rendering. No new config parser keys.

Nested composition review (ART-RUN-R3): composite stages expose
`conflict_with(other)->optional<fault_detail>` recursively; validation retains
the this-child index at each level. Existing leaf `conflicts`/`conflict_fault`
remains compatible. Do not invent an index-zero cause for a whole composite.
The generic WAV render helper returns a compile-selected typed failure tree by
value, with no fixed nesting limit. The default no-stage failure layout stays
unchanged. Existing app diagnostics expose the leaf dynamics cause and outermost
stage index; consumers needing full paths inspect the retained typed tree.
