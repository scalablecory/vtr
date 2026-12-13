# Contour API implementation: independent code review

Index: ids none. Subject: The Contour API's implementation.

- Date: 2026-12-12
- Reviewer: Codex, separate session from the author
- Baseline: in-progress implementation after `debdc18e`
- Contract: [API review and resolutions](../adhoc/smartvektor-patents-api-review.md)
- Owning plan: [smartvektor-patents](../adhoc/smartvektor-patents.md)

The parent requested read-only implementation review while its initial target
integration build reads source. No compiler, mutation or production edit was run
by this reviewer. The finding below is recorded before the parent adds its
failing regression and fix. The first read-only source pass is complete; later
tests, source edits and final validation still need follow-up review.

## CR-R1 — process-time stage-owned alias loses typed detail (medium)

`libraries/media/audio-process/include/vtr/audio_process/cascade.hpp`, the
process-time `stage_.aliases(input...) || stage_.aliases(output...)` branch
(line 195 in the unformatted implementation).

The revised API-R3 contract explicitly engages typed detail for a stage-owned
alias. Binding already calls `alias_fault` for detailed stages, but processing
calls only `aliases` and then `fail({error::alias})`. The new progress object starts
with no stage detail, so the base failure and its sticky retry both lack the
component cause and serial stage index.

Concrete scenario: bind a two-stage cascade successfully; pass a float input or
output window whose storage overlaps a dynamic node's workspace or processor
object. The aliases need not be dereferenced: the preflight range check should
reject them before admission. The expected result is base `alias`, zero admitted
frames and typed detail identifying the original dynamics `alias` plus the
offending stage index. The current branch deterministically returns only the base
category.

This is a source-confirmed mismatch between the branch and the documented
contract. An executable failing regression is pending the parent-owned build's
completion; it is not claimed as independently reproduced runtime evidence yet.

For detailed stages, call `alias_fault` for each external view and copy the
returned detail into progress before `fail`. Keep the old base-only path for
untyped/default stages. Test both first and second stages, untouched output and
histories, zero admission, and exact detail on sticky retry. Also ensure unrelated
base failures and successful/zero-progress results carry no stale detail.

## Review scope and status

Read the API resolutions and complete new control/preparation/workspace/processor
headers, gain-curve prepared transfer, core overlap utility, audio-process cascade
and serial stage, Contour adapter and compiled caller source, the split WAV
configuration/preparation/I/O/render headers and file main, and the changed
component CMake files. No further concrete production defect was found in this
source pass beyond CR-R1.
Unit migrations and new coverage are still being written by the parent; their
absence at this moment is not reported as a separate defect. No full validation
or final approval is claimed by this interim report.

The reviewed implementation substantively follows API-R1/R2/R4: positive ramp
products are rounded up within the uint32 frame bound; the shared processor ramp
advances before amount-zero bypass; reset restores current and target together;
and the node is noncopyable/nonmovable. Conflict checks are symmetric across all
regions when either is exclusive, including processor objects and cold geometry,
while permitting read-only plan/map sharing. Failed binding checks precede writes.
The remaining borrowed-node restrictions are explicit caller preconditions, not
runtime locking or ownership tracking. Selected bind/runtime faults are otherwise
copied by value; unrelated base failures start without typed detail. The independent
controller preserves bounded nonpositive gain while separating sustain and relief
timing. Numerical/artifact/behavior and mutation claims require the parent's new
tests and actual validation, not this inspection alone.

## Follow-up disposition after formatting

Read the frozen formatted implementation and new/migrated tests after the
parent's first integration runs. **CR-R1 is resolved in the current source.**
Detailed stages now use `alias_fault` for both external views, copy cause/index
into progress before failure, and retain that value on sticky retries. Default
and older untyped stages retain their base-only branch.

The retained `build/contour-api-cr-r1-before.log` was read: the unfixed source
compiled, then the selected alias case failed on `r.stage_detail` (one case, one
failure). The current native regression covers both input and output aliases for
each of the two stage indices, zero admission/publication, untouched output and
band histories, and original cause/index on sticky retry. The separate runtime
fault case checks that a later-stage arithmetic/state fault may advance the
earlier stage but publishes no partial output, and that unrelated output overflow
and its sticky retry carry no stage detail. This is meaningful failing-first
evidence supplied by the author's run, not an independent test rerun.

No additional concrete production defect was found in this follow-up. Read in
full:

- Six `dynamics_control_test` cases: the independent long-double controller
  recurrence at four rates; repeated power attacks with independent relief timing;
  finite/retargeted exact-endpoint ramps and invalid reset/update preservation;
  zero-amount punch-only advancement with frozen band history; timing/input/state
  rejection; and relief bounded by the recovering sustain cut. The last case
  deliberately supplies large residual relief so removing that bound is observable.
- Seven `contour_dynamics_test` cases: shared immutable plan/map versus mutable
  conflict rejection before reset; second-stage unbound validation cause;
  cross-access read-only-map/writable-scratch rejection; atomic/sticky typed runtime
  faults and absent unrelated detail; CR-R1 alias detail; ramp pause/reset; and
  binary64 two-band wiring across moving windows and backpressure. The map-alias
  test relies only on range checks before any typed scratch access.
- Migrated single-stage allocation/window tests in the cross-component model;
  the new core overlap-boundary case; prepared gain-curve assertions alongside
  its existing independent long-double transfer reference; and migrated dynamic
  band tests, including late-channel arithmetic atomicity and zero-amount bypass.
- Current controller, band preparation, workspace and processor headers; gain
  curve prepared transfer and core memory helper; cascade, serial stage and
  Contour adapter; the complete two-stage caller; the changed freestanding
  callsite; and the retained layout-measurement source.
- Split WAV error/failure/configuration/preparation/I/O/render headers and file
  main, including named diagnostics and copied causes before local nodes die;
  the changed simulation assertions/full-chain long-double oracle; the sample
  dynamics config; parser fuzz entry and both new timing/ramp seeds. The three
  new timing keys have explicit parser value/unit assertions. The parser header
  no longer includes rendering/process state, and I/O includes only its own
  error category and WAV contract.

The retained layout probe compares default cascade/progress sizes and alignment
with a mirror of the original fields, then prints selected costs. The parent
reports x86-64 bytes 104/48 for default cascade/progress, 144/80 for one selected
stage, 192/88 for two, and 40/16 for group history/geometry. Those selected costs
are explicit; this inspection is not a throughput measurement.

At this follow-up the parent reports 97 native cases passing GCC and optimized
Clang; ASan, final 77-TU tidy, broader gate/mutation/fuzz/artifact checks and timing
attempts are still in progress. No compiler, mutation, benchmark or runtime source
edit was performed by the reviewer. Final evidence must be recorded from completed
runs. This review does not establish preferred voicing, calibrated ZO fidelity,
universal artifact bounds or a real-time CPU budget.

## CR-R2 — default progress aggregate initialization changes despite equal layout (medium)

The parent identified this concern during final validation; source review confirms
the compatibility mismatch. In `61e30f20`, public `audio_process::progress` was an
aggregate whose direct elements were `consumed`, `produced`, `why` and `detail`.
The new alias is `basic_progress<no_stage_detail>`, whose first aggregate element
is the empty `fault_context<no_stage_detail>` base, followed by those four fields.

Existing caller notation such as

```cpp
audio_process::progress p{1, 1, audio_process::reason::need_input,
                          {audio_process::error::unbound}};
```

therefore no longer initializes the same public aggregate. The first scalar now
encounters the empty base aggregate; brace elision cannot assign it to an empty
base, and the legacy initializer is ill-formed. Equal `sizeof`, alignment and
member names do not establish source compatibility. The owner-facing contract
promises the original base-only/default progress API, so this should be preserved.

No compile was run by the reviewer while readers are active. The parent will
retain a legacy-initializer probe to establish failing-first executable evidence.
Provide a no-detail specialization with the original four direct fields and no
base; the selected detailed specialization can retain its typed optional context.
Check positional initialization, designated initialization and unchanged default
size/alignment. This requires no new default-path storage or processing work.

## Final CR-R2 disposition

**CR-R2 is resolved by `8f2fafbd`.** Read the committed no-detail specialization,
native compile-time positional/designated initializer assertions, native default
cascade size/alignment assertions, and retained
`research/projects/contour/progress_compatibility.cpp`. The specialization restores
the original four direct aggregate fields with their default initializers and no
base. Detailed progress retains its selected typed context; the default path
gains no storage or recurring work. The existing retained layout probe separately
checks default progress size/alignment against the original field mirror.

Read `build/contour-api-cr-r2-before.log`: the legacy positional initializer fails
to compile on the empty-base form, with the diagnostic that the fault-context base
initializer must be brace-enclosed. The parent reports the retained probe compiles
and runs after specialization. The report was committed before the fix in
`03e4f4cb`; this is meaningful failing-first source-compatibility evidence.

No additional source defect was identified in this narrow follow-up. No build,
mutation or runtime edit was performed by the reviewer. The parent reports all
97 native cases passed three hosted profiles before this narrow fix, 43 FMA cases
passed, the parser campaign completed 3,931,021 executions in 60 seconds with
179 edges/592 features and no finding, and stationary artifact numbers were
unchanged at printed precision. Affected consumers and gates are being rerun
after the compatibility fix; those final results remain the author's evidence
to record. Calibration, comparative listening and quiet performance-baseline
limitations remain explicit.

## Final read-only closure

Read the final freestanding probe's complete composition lifecycle. The static
cascade explicitly unbinds before the same state/frame scratch is reused by the
single dynamic cascade; that dynamic cascade explicitly unbinds before the node
and shared outer storage are borrowed by the two-stage composition. Both dynamic
nodes retain separate workspace and share only the immutable plan. The serial
probe exercises an actual live target update and admitted frame. No overlapping
processing owner remains from the earlier compositions. No issue was found in
this lifecycle follow-up.

Read `research/projects/contour/automation_measure.cpp` in full. It runs the actual
node on float32-quantized 120 Hz input at 10/48/192 kHz and amplitudes 0.2/0.5,
settles for two seconds, then fades amount from 0.8 to exact zero over the prepared
frame count. It independently tracks the band recurrence, verifies the discrete
increment decomposition and reports the largest gain step and gain-modulation
increment. Its abrupt-change comparator uses the preceding sample's gain and
band value. This characterizes that particular automation event; it does not
establish spectral/audibility/true-peak bounds or the behavior of re-enabling
frozen histories. The source states those limits. No measurement code or runtime
source was changed by the reviewer.

The parent supplies completed results: all five affected component gates pass;
the two-stage/live-update freestanding runtime probe passes all four QEMU profiles;
and all 40 serialized compile-valid retained mutations are killed (22 dynamics,
18 API/moved-parser/I/O), with zero invalid or surviving mutants. These results
were not independently rerun by this reviewer. CR-R1 and CR-R2 remain resolved;
no further concrete source defect was identified in the reviewed scope.

At closure the restored-source GCC suite, CLI/corpus/footprint and compatibility/
layout probes are still finishing, and final guarded performance attempts have
not been recorded. The author must record their actual completion and outcomes
separately; this report does not infer them from earlier runs. Numerical voicing,
calibration, broad artifact and comparative-listening limitations remain explicit.

## Author completion addendum

The final restored-source GCC run passes all 97 native cases, example, CLI,
default footprint and 38/41/42 corpus replays. Both retained compatibility and
layout probes compile/run after restoration; all mutation originals are removed.
All 40 valid mutations were killed with no invalid/survived results. Whitespace
and scoped riff-wave compliance checks pass. After owned jobs exit, all five
guarded timing attempts refuse at load 19.32 (limit 1.00), exit 75, with external
tidy processes confirmed in other worktrees. No benchmark ran. Final conditions
and logs are in the [implementation evidence](../../research/projects/contour/api-follow-through.md).
These are the author's completed results, not an independent rerun. Both review
findings remain resolved; the performance/calibration/listening limits remain.
