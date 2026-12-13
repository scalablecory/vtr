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
frame-atomic at the outer boundary. Detailed stages additionally supply typed
`validate`, `alias_fault` and `last_fault` operations. Their bind result and
process progress carry optional typed detail by value, including sticky retries.
Detail is absent on success, zero progress and unrelated base failures. The
default/untyped path retains base-only errors with no detail fields. Zero global
strength skips the entire wet stage. Reset also resets the selected stage.

`basic_cascade<Stage,double>` selects double output, admitting finite double
headroom before a surrounding mixer performs the final float32 conversion. The
default float specialization retains its non-template process signature, layout
and float-range checks. Double input/output overlap is rejected; exact float
in-place behavior is unchanged. `channels`, `ready`, `aliases`, `conflicts` and
`same_configuration` are passive transition queries. Readiness/equivalence recurse
through selected stages; unsupported custom introspection fails closed. Rights-aware
`conflicts_region(pointer,bytes,exclusive)` includes root coefficients and nested
stage regions, allowing shared immutable plans while rejecting writable overlaps.

`workspace_view{.states=..., .scratch=...}` groups caller storage; the earlier
positional bind overload remains supported. `serial.hpp` offers
`serial_stage<Stage,N>` for fixed-length homogeneous wet stages. It checks each
stage plus symmetric access-aware `conflicts(other)` before reset, allowing shared
read-only plans/maps and rejecting exclusive-storage or processor conflicts.
Its typed detail wraps the original cause with a zero-based stage index.
Composite stages expose `conflict_with(other)` with an optional typed cause;
serial-of-serial validation retains each child index recursively. Leaf stages
may retain the earlier `conflicts`/`conflict_fault` protocol.
Each serial child also supplies `conflict_fault()` for its typed alias cause;
`conflicts(other)` compares exclusive-vs-all borrows in both directions.
Serial processing may advance scratch/earlier stages on failure; the outer
cascade owns all-channel output publication. This is synchronous frame composition,
not a complete graph scheduler. See the
[two-stage caller](../contour/examples/chain.cpp).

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

`audio_process_test` (seven cases) covers the static and optional-stage paths, an
independent gain reference, partition invariance, frame-atomic failure, bypass, alias
rejection, caller canaries and the layout compatibility assertions;
`contour_dynamics_test` covers the serial-stage composition and its typed faults.
Example `audio_process_example`; benchmark `audio_process_bench`, with no numbers
recorded yet: its first baseline needs a quiet machine. Per-test evidence, the reports
and the composition specs that hold this library's mutations are in `tests/README.md`.
