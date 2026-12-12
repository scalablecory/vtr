# Contour API implementation: independent code review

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
