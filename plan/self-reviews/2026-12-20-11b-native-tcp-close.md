# Self-review: native TCP close correction and integration

Date:2026-12-20. Author: the same Codex M5 holes/native-integration worker.
Owning work: [phase11b](../done/phase-11b-io-model.md); evidence:
[native integration](../adhoc/m5-native-integration-results.md). The separate prototype
inventory is plan/adhoc/m5-holes-results.md on preserved codex/m5-holes755e5681.
Branch: codex/m5-native-close-integration. Reviewed runtime190d1540, report04b5a7bc,
native merge7bf97f56, checked/pushed main77cc3dc1.

Lead notes: clean merge, exact candidate-tree equality, no runtime fixes. The later
commit refreshed image/table documents only. Lead-reported deps/compliance, m1_sim,
hello_web_memory, named images and image-document check passed. Actual final x86
text1075425(+560), EFI1437696(+512), minimal337920 were recorded. This is a review of
the native corrections, not0053/0054 adoption or completion of M5/TAP work.

## Process

I would settle the complete bounded native shared fixture before broad legacy
mutation coverage. The first adapter failure exposed a real existing-contract defect:
an empty pending read waited for peer/protocol drain after local close. The peer-close
case later exposed a second defect, after57first-fix proofs. Those passes remain
historical evidence; finishing the scenario investigation first would have avoided
proving an engine that was still changing.

Separating ordinary native fixes from the proposed listener/stream experiment was
the right boundary. The listener is an existing adapter with a receive copy, not a
native zero-copy backend. Knowing the final deliverable, I would create the independent
main-based branch earlier and budget its dependency graph separately. Identical runtime
files did not make prototype buffer/pool/async-io/held-buffer dependencies equivalent
to main. The cherry-pick conflict was only CHANGELOG context; unrelated prototype
held-buffer prose was excluded. The fresh TAP branch must incorporate checked main's
marker refinement before using the preserved prototype as current source.

## Inefficiency

Validation started before every relevant boundary was settled. The prototype complete
gate cost916.74s, initial main complete gate809.45s, and refined netstack gate689.63s.
The last repeat was required by a real correction. Checking an actual unaffected
consumer of shared wait_node at the first static comparison would have saved the
initial main netstack pass. Unchanged pure TCP validation was correctly retained.

Very short initial tool waits also caused unnecessary lead/worker round trips for
commands that finished in3–20seconds. Using up to30seconds for known warm short work
allowed terminal commands and restoration to complete in the same turn. Actual live
jobs still needed the agreed handoff and owning exit; an observer exit is not a verdict.
Once, I incorrectly continued two read-only captures after a footprint call yielded
inside one functions invocation. No second heavy job ran, but the boundary was violated.

I printed a roughly14000-hash manifest instead of extracting its relevant fields;
the huge truncated output bought nothing. Reports also took too long to reconstruct
from manual receipts. Small schema-aware queries and a result ledger produced during
execution would reduce both costs.

## Rework

The first close draft missed direct bytes whose reader wake was already queued.
At detach the reader pointer may be null, and slot release can precede await_resume.
Capturing the count at ordinary wake, before removing the reader, was essential.
The final read snapshot preserves lease/count before cancellation or lookup; completed
writes retain done_ success first. Unread ring bytes are not already-delivered data.
The deterministic queued-wake case and killed fault cover that distinction.

The shared peer-close loop initially mixed fixture progress and protocol behavior.
TX8192 accepted64small writes without needing network progress; TX512 alone produced
a different bulk virtual timeout. Test-only nodelay/quickack and real counters then
showed41frames,512unread bytes and no reset after application close. That justified
the narrow engine correction, not changing production defaults or weakening assertions.
The lead also caught two test mistakes: another read after EOF need not advance the
network, and a fixed byte pool was in a coroutine frame. The corrected fixture owns
the pool outside the frame and uses bounded network progress plus a public write oracle.

The important cost mistake was common wait_node.closed. Its sizeof stayed unchanged,
but UDP initialization widened movb→movw and grew DHCP/DNS/NTP functions2bytes.
Padding was not a zero-cost proof. TCP-only read/write markers restored complete
relocation-normalized KVM UDP caller instruction sequences. The selected32bit write
awaiter grew84→88bytes; that real cost was reported rather than hidden.

Mutation77 required supported-domain analysis: its count clearing was redundant after
TCP layout/validation gating. The lead approved an explicit expected survivor under
the goal delegation, and a
meaningful allocation-charge companion was killed. Mutation155's prepass compiled a
TU that did not instantiate its faulty lambda; the actual oracle rejected an unused
capture. `(void)held` preserved the fault in valid C++, which was killed. Production
code was not changed to accommodate a malformed mutant.

I initially grouped TCP1 with pure TCP2/3 for reuse. TCP1 has a combined TCP/native
oracle, whose native half consumed the changed marker header. Reproving the complete
entry cost2.92seconds and corrected that overbroad claim. Component names and unchanged
case bodies are not dependency equivalence.

## The work product

The final changes are narrow: local application completion is separate from FIN drain;
existing orphaned state reports lost pending/late accepted data. The guard follows
duplicate trimming/window clipping. shutdown_write retains half-close, with ACK/FIN,
duplicate and out-of-window controls. RFC9293 SHLD-3 is conditional SHOULD, not MUST.
TCP-specific ownership state leaves shared UDP/listener/timer initialization alone.
I would not add another waiter layer or bit packing merely to hide the selected32bit
write cost; that would need its own evidence and is not necessary for this correction.

The independent ordinary tests reuse existing providers and do not depend on the HTTP
prototype. The excluded layout OBJECT proves compilation/layout, not Cortex/RV boot
or native HTTP behavior. A64 text+2048 is explained by coverage+340 and gaps+1708,
including existing vector alignment, not2048new named code bytes. The A64 control's
full ELF hashes differ despite matching runtime payload; the report preserves that
limit. hello_minimal selects TCP and was correctly rejected as an unselected control.
The larger HTTP/TAP comparison and adoption verdict remain open.

## Scripts and tools

Repeated scratch captures retained inputs, commands, configs, objects, sections and
assembly, but hard-coded paths and revised labels made reuse cumbersome. A proposed
`tools/footprint/capture.py` should accept tree/preset/artifacts/output, retain revision
plus dirty patch/hash and actual dependencies, and refuse overwrites. It would replace
several scratch scripts and avoid mislabeling an uncommitted patch as a later clean tip.

An optional machine-readable mutate.py result should retain full spec/index, combined
oracle identity, built/unchecked status, baseline, actual exit/elapsed and restoration
hashes. The scratch ledger checked192unique entries against33logs; generating that
record directly would save transcription and avoid repeated mutations.json basename
ambiguity. Expected survivors and CMake0built/1unchecked command kills must stay distinct.

A static helper taking matched ELFs and explicit function patterns could retain raw
instructions and compare relocation-normalized opcodes/operands/target symbols alongside
layouts. It would have caught the UDP initializer early without claiming speed. Build
tools should also retain failed compiler diagnostics before successful rebuilds overwrite
their standard log; the initial adapter declaration-error log was lost that way.

## Instructions

CLAUDE.md's strict pay-for-use rule forbids extra "code, object fields, global
initializers, allocations, atomics or recurring work." The rule was correct; I
under-enforced it with sizeof and no-network controls. The worker's instruction to
compare a program that does not opt in needs an unaffected consumer of the shared
helper too, not only an image omitting that helper.

"Before the first named script-test run ... inspect check.py test --plan" prevented
a broad boot_smoke_qemu fallback; explicit targets avoided it. "A background command
... end the turn" also protects source ownership. Improve the initial wait for known
short work rather than weakening that boundary. Run the existing format-only step
before static capture: the final gate's harmless comment alignment otherwise added
another source-hash transition to explain, without justifying another gate replay.

## Recommendations

- **[agent/prompt]** Settle bounded native shared scenarios before legacy sweeps; isolate
  independent ordinary fixes on checked main early when prototype dependencies differ.
- **[rule/skill]** For shared state, inspect an unaffected consumer that still constructs
  the helper. Compare actual initialization/code and both-width sizes; padding alone
  or a no-network image is insufficient.
- **[script]** Add durable mutation records with full spec/index, combined oracle closure,
  compile/unchecked distinction, owning result and restoration evidence.
- **[script]** Consolidate immutable static captures/function comparison and retain failed
  builds, including revision-plus-dirty-patch provenance.
- **[agent/prompt]** Use up to30seconds for verified warm short commands; keep potentially
  yielding launches separate, format before static capture, and distinguish historical,
  final-source and post-report snapshots. These recommendations implement no policy.
