# audio-transition

Status: experimental (0.1.0).

Untrusted input: none
Footprint gate: `audio-transition_footprint`

Caller-backed structural changes between two synchronous float32-input,
double-output banks, initially `audio_process::basic_cascade<Stage,double>`.
Include `vtr/audio_transition/processor.hpp`; link `vtr::audio-transition`.
Query `requirements(channels)` and provide two disjoint double frame buffers.
Bind a ready source without resetting it, then `transition_to` a separately
prepared/bound candidate. Admission preserves both histories and pending controls.
Bank/stage readiness and symmetric mutable-storage conflicts are checked.

## Ownership and lifecycle

The active bank and its plans/states/nodes remain exclusively borrowed until
replaced or unbound. A candidate is borrowed only after accepted admission,
through warmup/fade or completed cancellation. Caller serializes permitted live
control setters; no processing/reset/rebind/move while borrowed. An equivalent
settled configuration returns `unchanged`: source remains active, candidate
history is ignored and untouched. Inspect `active_bank`/`target_bank` for lifetime
authority. Unsupported custom-stage equivalence conservatively returns false;
custom readiness/conflict predicates are required for transition admission.

Warmup processes both banks but publishes source. Linear fades use exact source
and target endpoints, weights summing to one, then switch active only after the
last frame commits. Cold histories can still differ audibly. Linear interpolation
does not guarantee constant magnitude for phase-different signals.
Cancel during source-only publication immediately releases target. Otherwise
`cancel(N>=2)` starts from the last published weight, returns to exact source in
N frames and retains target until that endpoint commits. Repeated cancellation
is busy. Reset explicitly discards continuity, resets only the current active
bank and releases target. Unbind releases both without resetting either.

## Limits and frames

No allocation, OS, coroutine frames or whole-stream buffering. One frame each of
input/output is sufficient. `process` honors output capacity and frame budget;
events are scheduled by admitted frames, not calls. Warmup delays a requested
change, without delaying the audio. Query arithmetic and warmup+fade count are
checked. Work and plans may not alias audio, objects or one another. Float exact
in-place input/output works; partial overlap fails before admission.

All-channel input preflight precedes bank processing. Arithmetic can advance
either bank, but output commits whole frames. Failures stick and preserve bank
identity and its progress/base/stage cause by value. Failed cancel cannot release
borrows prematurely; reset or unbind is explicit recovery. Output permits finite
headroom beyond unity, rejects float32 overrange, and never normalizes or limits.

## Known hazards

Crossfading controls structural discontinuities; it cannot warm a cold filter
instantly, prevent phase cancellation or guarantee headroom. Two double bank
outputs are mixed before the single float32 conversion. Caller-owned plans must
survive their bank borrow. Sharing immutable coefficients is allowed; mutable
state and selected-stage resources must be disjoint.

## Not supported

Automatic graph scheduling, latency compensation between banks, resampling,
concurrent mutation, equal-power fades, automatic limiting, arbitrary bank I/O
types. Banks must have equal channels and intrinsic latency.

## Verification

Endpoint/commit ordering, preserved excited histories/no-op lifetime, warmup and
bounded cancellation, busy/failed admission, count overflow, sticky atomic
publication failures and window/budget/backpressure invariance are tested.
The full library gate passes GCC, optimized Clang, ASan/UBSan, four freestanding
links, lint, dependencies, standalone and release checks. Updated composition
smoke executes on all four QEMU profiles. Independent review ART-RUN-R1/R3
exposed nested ownership/fault defects; their failing-first repros now pass.
The numerical, allocation, FMA and mutation ledger lives in the
[artifact report](../../../research/projects/contour/artifact-validation.md).
CPU baseline awaits a quiet machine; no throughput claim is made.
