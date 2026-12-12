# audio-process

Status: experimental (0.1.0).

Target `vtr::audio-process`, include `<vtr/audio_process/cascade.hpp>`.

Untrusted input: none
Footprint gate: `audio-process_footprint`

Portable interleaved float32 cascade execution on signal-filter sections.
`requirements(C,S)` queries C*S caller-owned typed states and C double scratch
values, with alignment constants and checked size arithmetic. `cascade::bind`
validates borrowed immutable coefficients and caller storage before reset;
`process` reports admitted/committed frame counts plus need_input, need_output,
yielded or a sticky named fault. `reset` clears state, `unbind` releases borrows.

One input/output frame suffices; no lookahead or entire-stream requirement.
Exact in-place or disjoint buffers are accepted; partial overlap and storage/
coefficient aliasing are rejected. Invalid input rejects the whole local frame.
Arithmetic failure can advance state and admit the input frame, but no partial
output frame is committed; failure stays sticky until reset/rebind. Strength in
[0,1] blends dry and wet outputs; nonnegative linear gain follows. Both banks are
not stored: this component performs static prepared processing. Explicit zero
input implements a caller-selected tail; EOF/graph scheduling/control events
belong to the surrounding driver. Arbitrary section/channel counts are bounded
by caller storage and checked size arithmetic.

`basic_cascade<WetStage>` optionally composes a statically selected binary64
frame stage after section evaluation and before dry/wet blending/output gain.
`cascade` remains the empty-stage alias; `[[no_unique_address]]` and compile-time
branches keep that path free of stage fields/work. A selected stage implements
`valid(channels)`, `aliases(pointer,bytes)`, `reset()`, and
`process(span<double>) -> expected<void,fault>`. Its immutable/exclusive borrows
must outlive the outer binding, participate in alias checks and be independent
of the outer coefficient/state/frame scratch. Stage errors are sticky and
frame-atomic at the outer boundary. Detailed stage state/error stays with the
borrowed stage object rather than adding fields to the base filter. Zero global
strength skips the entire wet stage. Reset also resets the selected stage.

## Ownership

Synchronous, no retained input/output views beyond documented binding borrows.
All library storage belongs to the caller. No heap allocation, exceptions,
coroutines, OS API, global mutable state or background work. Cancellation is
returning from the synchronous call; there is no in-flight operation to reclaim.

## Limits and frames

No internal allocation or coroutine frames. Limits and rejected domains are stated above; sample blocks use caller spans.

## Known hazards

Frozen numeric validity does not promise audible transparency or arbitrary-waveform headroom.
Callers must preserve valid spans, exclusive writable storage and any immutable
coefficient borrows; floating-point arithmetic assumes IEEE nearest rounding and
gradual underflow.

## Not supported

Resampling, device/file I/O, automatic loudness, noise shaping and universal moving-control guarantees.

## Verification

Seven `audio_process_test` cases cover the static and optional-stage paths, including
17-section independent gain, partition invariance, frame-atomic failure,
overflowing-wet bypass, alias rejection and caller canaries. The full component
gate and independent review are tracked for the current change; the standalone example is `audio_process_example`.
FMA, mutation and allocation-watch evidence is recorded in the
[validation report](../../../research/projects/smartvektor/wav-example.md).
`audio_process_bench` provides the first benchmark target; quiet-machine baseline
numbers remain pending and no throughput claim is made from smoke runs.
