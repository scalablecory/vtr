# Native TLS record adapter self-review

## 1. Header

Date: 2026-12-19. Worker: Codex m5_tls_record. Task: phase11b's prototype TLS
record adapter using phase10 record code. Branch: codex/m5-tls-record.
Accepted code checkpoint: 71d4405d. Accepted report: e2f2b4f3.
Owning report on the prototype: plan/adhoc/m5-tls-record-results.md.

There was no source-to-main merge: the lead accepted prototype evidence only.
Checked main 194af811 was already an ancestor; no artificial merge was needed.
Lead fix 567282c5 regenerated PLAN after my phase11b tick. The lead reports its
deps job 73769 captured EXIT 0 in 104 s, with a clean tree and no active jobs.
Review independently checked the source/error-state changes, 21 native cases on
GCC/Clang/ASan, the final gate, 12 retained binary hashes and compile/source provenance.
Adoption, constrained-profile evidence and the M5 verdict remain open.

## 2. Process

I would start with a small state table spanning plaintext/protected input, dropped
records, both closure warnings, fatal alerts, local framing/open refusal and transport
failure. Then I would walk the actual caller's next permitted operation through that
table. Reading the record functions alone did not establish this adapter's complete
failure path. My initial claim that the caller handled alert responses contradicted
the implementation: receive failure disabled every output operation.

The lead review corrected that with one explicit terminal-alert send through the same
owned ring, not a handshake pump. A pending accessor distinguishes local refusal from
peer-fatal/truncation errors that can raise the same failure kind. Capacity refusal
retains the alert without sequence advance; successful issue consumes it once; output
failure forbids retry. The composition closes after its final best-effort attempt and
awaits earlier operations. I should have specified this before implementing the happy
path, along with nonfatal user_canceled delivery, dropped CCS and empty application data.

I would promote the shared fixture before its first external use, run source/release
preflight on the newly public header, and inspect real caller frames before writing the
cost report. The bounded scratch plan, checked-main handoff and separate worktree were
useful; the late discovery of interface obligations was avoidable.

## 3. Inefficiency

The first cross-component test-header inclusion cost a 98 s deps failure. After promotion,
missing public type comments and a test local spanning 34 lines cost another failed
combined run: tidy 42.9 s and deps 106 s. Explicit source lint on the promoted header and
release-only checking immediately after the move would have found these cheaply.

The cold standalone TLS build expanded to 599 targets, including dependency tests and
benchmarks. It took 302.3 s to build and 37.4 s to test, although the component's five
consumers compiled at steps 1-5. I preserved the confirmed live run rather than restart
it. The final warm standalone build took 2.1 s, tests 34.9 s. This is concrete support for
the existing plan/tools.md header-only standalone-shortening request from the
2026-12-14 13j tls_stream self-review, not a new duplicate request.

The full native mutation rerun after terminal state changed was justified: it covered
shared read-error and write-constructor behavior. Replaying unrelated earlier prototype
mutations would not have been. Capturing early jobs without unbuffered Python also
made progress less visible; later jobs retained unbuffered summaries and live handles.

## 4. Rework

- A pipelined fixture generated two records as operands of string addition. GCC
  evaluated the stateful seals in a different order from Clang. Named sequential
  statements fixed it. Direct test-side promise consumers now rethrow stored failures
  before taking values, so the real failure is not hidden behind a has_value panic.
- The native queue fixture was private to async-io tests. I initially included it from
  TLS tests despite AW-24. Promotion 4229999d was a 100% move with matching blob
  182eb184aa0989e68c4541ab347723a763c68fca. Two caller includes and two mutation paths
  changed. The public scanner also required a header-only pools dependency; README
  Files and two type comments were additional integration obligations. Minimal-consumer
  footprint stayed unchanged. The original pure-move proof remains distinct from later
  comment edits.
- The initial delivery constructor was public without establishing the endpoint's
  ownership state. Caller search found no outside need; private/friend access fixed it.
- I treated every non-close alert as fatal despite alert.hpp and connection.hpp already
  distinguishing user_canceled. Review added warning/data/close, CCS and empty-record
  cases. This was a missed existing contract, not a missing requirement in the brief.
- The selected example awaited read at two call sites. Clang embedded two 280-byte read
  frames: receive 624 bytes and exchange 896. A one-site loop reduced them to 408 and 680.
  The measured library read frame remained 280; GCC's read was 392. I should have applied
  the existing call-site rule to the example from the start.
- The first ownership mutant was INVALID because replacing ownership left storage
  unused under -Werror. Only the mutant was repaired, using reset then move; no production
  warning suppression or assertion weakening. Fresh compile/baseline/oracle killed it.
- My final summary omitted the changed phase11b file and its generated-PLAN handoff.
  The lead found stale generated output and fixed it in 567282c5. I had correctly left
  PLAN ownership with the lead but failed to make the pending update explicit.

## 5. The work product

The separate record endpoint is the right scope for this prototype: existing record
APIs, caller-installed directional protection, retained in-place delivery and owned
ring output, without a byte-stream facade or handshake rewrite. Its limits are explicit:
one delivery/read, endpoint outlives delivery, maximum-record contiguous capacity, and
whole-stream cancellation. Parts counting can later improve ownership without hiding
today's pinned-window constraint. No further restructuring is warranted before verdict.

The terminal path now has a complete caller action: local refusal can be reported using
existing owned output even with earlier pending writes. Ordinary operations remain
refused. Constexpr terminal/ordinary constructor tags keep that permission explicit.
The final endpoint is 328 bytes, delivery 88 and write awaiter 96; separately owned
directional protection and 16,645-byte buffer capacities are not buried in that number.

The selected workload does not execute terminal-error sending. Its static code delta
includes existing protection and example setup; it is not an equivalent-duty speed
comparison with raw transport. Generic freestanding probes were up to date, not proof
that they instantiate this endpoint. The report correctly leaves selected constrained
evidence and broader adoption costs open.

## 6. Scripts and tools

I repeatedly inspected logs, process state, frame output and artifact paths. A retained
run summary should take a run directory/source revision and report its live handle or
terminal exit, compiler/policy, clean baseline count, compiled/invalid/killed counts,
and surviving artifact paths. Extend the existing retained test-log summary request in
plan/tools.md (ordinary interoperability peers, 2026-12-19) with mutation batches and
log rotation, rather than filing another generic evidence-summary tool.

Ordinary build/logs rotation removed older causal logs during later proofs. I preserved
the initial collected output as a ledger, copied remaining causal logs, and retained
complete final stdout. The final proof is 25 compiled, 16 clean baselines, 25 causal kills,
not an inference from five remaining failure files. The initial INVALID attempt remains
separate history. Successful runs were not repeated merely to recreate rotated logs.

The shared-fixture estimate selected all 92 async mutations because include paths changed
oracle inputs: 51 oracles and a 74 min estimate against cf96eeee. The lead approved exact
proof reuse from the byte-identical fixture, fresh full 90-case tests on all three
policies, and fresh compile/baseline/kills for moved entries 49-50. After terminal state
changed, the entire 25-entry native spec was freshly run. Those are different evidence
decisions, and the ledger records their bases rather than calling every selection green.

The lead requested 12 clean binaries outside build/ with verified SHA256SUMS, four exact
compile rows per preset, toolchain versions and source/tree provenance. That preserves
historical selected/raw/unselected/test artifacts for the next parts unit without
rebuilding them after ownership changes. Warm-tree ownership must remain an explicit
handoff, not accidental reuse of another worker's build.

## 7. Instructions

The existing instruction "Inventory the component's own fixture providers before
reusing another component's example or test headers" was correct; I did not carry it
through promotion, public dependency closure, Files indexing and public-header lint.
Likewise, "After each library's first commit, and before the first gate" followed by
release/lint preflight would have reduced the cost of my missed integration checks.

The code rule says "A coroutine awaits each callee coroutine from one call site".
It already covered the example's frame duplication. This needs application, not another
rule. A focused reminder about sequencing multiple stateful fixture calls would add
something distinct from the existing GCC co_await operand warning.

The worker says "Don't edit PLAN.md ... (the lead does) ... say so in your report" and
"Tick what landed". These were not contradictory. I should have reported the phase tick
and requested its generated update while idle, under the existing no-jobs handoff rule.
No new permission barrier is needed. The lead's scope and final review directions were
clear; the missing caller/error work was mine.

## 8. Recommendations

- [agent] At shared-fixture promotion, enumerate public dependency closure, Files row,
  type-comment lint and moved mutation references before expensive checks. Apply the
  existing early release/lint procedure instead of duplicating it.
- [rule] Add a short test-fixture example sequencing stateful generation in separate
  statements; GCC and Clang can choose different addition-operand evaluation orders.
- [script] Extend the canonical 13j tls_stream header-only standalone-shortening item
  with this 599-target/302.3 s observation and a component-consumer target inventory.
  Preserve the standalone packaging check while avoiding dependency test/benchmark work.
- [script] Extend the existing retained-log summary request with mutation source hashes,
  baseline/compile/verdict counts and rotation-safe artifact capture. Never reconstruct
  a batch verdict from only the retained failure-file count.
- [skill] Make the final worker report explicitly enumerate changed phase files and
  whether the lead-owned generated-PLAN update is pending or completed. Use the existing
  idle-tree handoff; do not add a new approval step.

These are observations for lead filing, not changes implemented by this review.
Review validation: none for runtime tests, QEMU or mutations; text only. Existing rules
and canonical tool requests were searched as described above. No source changes,
additional builds, push or cleanup were performed for this self-review.
