# M5 native HTTP continuation: worker self-review

Date: 2026-12-19. Author: Codex continuation worker m5_native_report.
Task: phase11b native HTTP prototype closure and evidence integration.
Branch: `codex/m5-native-http`. Reviewed revision: `2001989c`.
Owning report on the prototype branch: plan/adhoc/m5-native-http-results.md.
Main-into-prototype merge: `28c322af`, incorporating checked main `8d8f658c`.
Lead notes: no conflicts or lead source fixes; exact metadata diffs, unchanged
C++/CMake inputs, caller searches, report boundaries and deps exit0 accepted.
Prototype source remains off main pending its verdict. This retrospective is
text only; tests, QEMU and mutations: none newly run for this self-review.

## Process

My work was recovery, evidence reconciliation, metadata integration and reporting.
Predecessors implemented the source, ran functional/gate/image checks, collected
measurements and launched the closing mutation jobs. I did not execute those
historical builds or measurements. I observed the inherited HTTP job finish,
joined its proof with the separately completed repairs, integrated only approved
metadata and checked main, and ran final specification/docs/diff/dependency checks.

The useful starting point was an exact source checkpoint and live-job inventory,
not the stale scratch plan. That plan still named an earlier worker and pending
checks which had finished. I removed it after replacing it with a report separating
historical execution, current source identity, final results and remaining gaps.

The inherited run was not restarted. The final407unique library entries retain
394kills,12expected survivors and one unexpected survivor54. The report preserves
that negative result. HTTP44's separate successful AArch64 compile/baseline/kill
closes a compile-prepass gap; HTTP8 and uring16 have separately corrected valid
mutations. The original failures remain visible rather than becoming runtime kills.

For a future continuation, prepare one small durable handoff artifact at launch:
exact revision, entry selection, per-entry preset, source/command equivalence,
process ownership, terminal-result path and unmodified-tree status. Update it in
place when its facts change. A long chronological checkpoint is useful history,
but costly to reconcile when several paragraphs still describe terminal jobs as live.

## Inefficiency

The original407-entry run took approximately83.19minutes, rather than its rough
6.6-hour estimate. The separate HTTP runtime pass took1481.78s. These are observed
durations of inherited runs, not timing measurements performed by me. One sample
does not justify an estimator adjustment.

The old matcher caused HTTP clean-baseline refusal after its expensive compile
pre-pass. Checking the affected frame selectors and baseline first would have
avoided that late discovery. Later, a256-byte frame perturbation produced6400B,
below an unchanged6976B cap. The expected mutation property had become false as
frames shrank; passing a budget check was then correct behavior.

I initially searched for the literal op.token() and got unrelated stop.token()
suffix matches. A word-boundary search eliminated the noise. Public API removal
checks should distinguish receiver names instead of treating substring hits as
remaining callers.

## Rework

The report had to reconcile several histories: the original full gate without a
recoverable aggregate exit, its separately corrected HTTP gate, original mutation
compile failures, the corrected entries, and a final runtime pass in another tree.
No successful unchanged component suite was replayed. I staged the new report
before docs-check so the tracked-file scan actually included it.

HTTP44 was unchecked in the original pre-pass because its AArch64 compile database
did not exist until a subsequent baseline configured that profile. The completed
separate44run provides proof; the earlier unchecked count alone did not. The tool
should expose each unchecked entry's reason and effective preset immediately.

The lead deferred further54repair close-out and the earlier additional late-EOF
probe after unexplained automatic worker flags. I preserved the reserved artifacts,
continued unrelated validation and did not integrate the54proposal. These are dated
session events, not security findings, repository rules, or blanket restrictions on
future correctness work. They do not turn incomplete evidence into a passing gate.

## The work product

The native implementation remains an experiment: carry/append have functional
evidence, adjacent is absent, completed heads are copied once, and the full legacy
bridge fails pending-read local cancellation. Instruction cost still regresses and
ring operations do not fall. The report must retain those facts through the verdict.
More cleanup or a new architecture proposal in this continuation would obscure its
bounded purpose; the queued prototype work and independent review are the right homes.

The final integration has no C++/CMake difference fromd1f64096. Only approved matcher,
mutation validity and verified-preset metadata changed. Reusing the exact source and
artifact proof avoided another full407run. Reuse requires explicit equivalence,
including each changed replacement and effective oracle; a matching branch name is
insufficient. No new code was copied in my continuation.

## Scripts and tools

Two bounded improvements would replace repeated manual reconstruction:

- Extend mutate.py's result output with a durable per-entry manifest: source and
  replacement hashes, effective preset/oracle, compile status/reason, baseline,
  verdict, elapsed time and aggregate exit. Input is the existing selection; output
  is a short summary plus a machine-readable artifact. This would make joined proof
  auditable without comparing several logs and manually locating the unchecked entry.
- Give check.py gate a durable stage/aggregate result file independent of its owning
  tool session. Include revision/input identity, completed stages, elapsed time and
  final exit. This would preserve the distinction between per-stage passes and a
  proved overall exit after a worker disappears. It would not justify restarting a
  live process or treating incomplete stages as passed.

These are proposals for plan/tools.md, not implementations. The existing frames.py
budget-writing item addresses generating budgets; it does not establish that an
over-budget mutation still exceeds an unchanged budget. Existing syntax-probe tool
items likewise do not provide per-entry mutation execution provenance.

## Instructions

The worker rule "Replace superseded current-status evidence in place" already
addresses stale handoffs; no duplicate rule is needed. The existing one-writer
rule and lead's no-jobs handoff prevented integration into a mutation-owned tree.
The merge-worker image-provenance guidance also already covers architecture-specific
artifact proof. Keep those instructions rather than adding this incident's names.

The brief's "do not duplicate" direction worked because it supplied source, hashes,
logs and exact missing proofs. Its general form belongs beside the merge-worker
brief guidance: inventory adopted validation and its actual proof boundaries before
authorizing a replacement run. New gaps receive affected checks, not a blanket replay.

## Recommendations

- **Skill, merge-worker section1:** for a continuation, request a compact current
  job/proof inventory with input identities and terminal artifacts; verify reuse
  explicitly and name only the missing checks. Existing stale-status and per-image
  provenance rules remain in force rather than being duplicated.
- **Agent, vtr-worker first validation:** before a long mutation selection whose
  affected oracle is a frame gate, run the clean selector check and verify that its
  claimed growth fault exceeds the unchanged cap on the effective compiler. Do not
  adjust the cap merely to kill the mutation.
- **Script, plan/tools.md:** extend mutate.py with per-entry effective-preset and
  compile-reason/result provenance, including missing compile databases, plus durable
  aggregate exit and input hashes suitable for checking joined proof.
- **Script, plan/tools.md:** persist check.py gate stage and aggregate results so
  a worker-session loss does not erase the only record of the overall exit.

These are observations for lead disposition. They change no rule, tool, source,
plan scope or adoption decision by appearing in this self-review.
