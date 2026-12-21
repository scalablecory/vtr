# Prototype functional review self-review

## Header

2026-12-20. Task: fresh bounded phase11b/M5 prototype correctness review.
Branch: `codex/m5-prototype-review`. Reviewed off-main report23ac977f,
runtime/source80b574b3. The lead accepted the report and copied only its three
review artifacts and finding dispositions to checked maincabf6272; no runtime
source was adopted. Lead-reported complete deps actual0/ext109.21 and push0.
This retrospective starts from refreshed09153710, whose merge changed only
documentation/instructions. The lead retained main's index formatting, reconciled
the inherited phase provenance and generated PLAN, and reported docs/index/diff
checks passing.

## Process

The durable read inventory before execution worked. Full source reads preceded
the focused ordinary shutdown model; retained evidence was checked by exact input,
artifact and closure identities rather than replaying337/407/169/459 selections.
I would begin the report with its required Index declaration and one heading per
finding, then maintain the inventory directly beside it. Moving the scratch notes
there at closeout added an unnecessary path transition.

## Inefficiency

Several combined source reads exceeded the output budget. I marked their incomplete
coverage and used bounded rereads, but those calls spent context without finishing
the intended read. File-size inventory should determine the ranges before each
combined read. Repeated chronological inventory commits preserved continuity but
left obsolete pending lists that needed an explicit final coverage summary.
The first docs-check --help request returned CLI exit2 because that tool accepts
check names; reading its short main function then supplied the correct invocation.

## Rework

The lead added required Index lines and converted inline PRV-04 into its own heading
so all four IDs registered. My text checks passed but did not establish review-index
integration. I should have read indexes.py's declaration/heading vocabulary before
the first report commit. These were report integration fixes, not runtime repairs.

The HTTP pending-arena-target question was dismissed after tracing the public caller:
pulling handlers receive body_stream and cannot set the concrete pending target;
streaming handlers can, and their caller clears it before drain. No extra oracle ran.
The owner's defer/continue steering therefore created no remaining investigation,
new M6 hold or standing restriction. I should have completed that interface trace
before discussing an additional probe.

## Work product and proof scope

PRV-01 uses real stream operation awaiters and their existing outstanding-operation
guard, with close completion delivered later by the fixture's ordinary event path.
The GCC child-isolated normal-completion assertion failed: build3.0s, test0.3s,
owning exit1. This proves the generic adapter contract failure; it does not claim
every concrete isolated empty shutdown is delayed. Concrete backends can queue it
behind an earlier send. The repro patch was retained and source restored exactly.

PRV-02 and PRV-04 remain plausible static findings, without fabricated giant spans
or new runtime probes. PRV-03 is a public-header contract omission despite correct
README prose and static tables in current callers. The report separates those
classes, dismissed questions, wrong docs and existing failed adoption criteria.
No broad proof count became a claim that every prior causal log was independently
reread. The next units should repair the lead's concrete M5 homes from main.

## Scripts and tools

Read-only hash/ledger summaries confirmed frozen artifacts and distinguished four
affected shared-contract oracle closures from retained zero-change graphs. Those
small Python summaries were one-off inspection, not new repository tooling.
The existing plan/tools.md request for `indexes.py declare REPORT PREFIX` already
addresses declaration entry; no duplicate tool request is needed. A declaration
helper would not by itself catch an inline finding missing from indexed headings.

## Instructions

The adversarial-review skill requires a committed report with stable finding IDs,
but its report section does not mention the Index declaration or indexed heading
shape. The worker says to run `indexes.py write reviews` after ticking review IDs;
this review intentionally made no phase ticks, so I applied that too narrowly.
The existing index tool vocabulary was authoritative and available. A short report
preflight reminder would prevent this omission without adding an approval pause.

## Recommendations

- [skill] Add declaration and one-heading-per-finding checks to adversarial-review's
  report preflight, using existing indexes.py rather than a parallel index format.
- [script] Keep the existing declare-helper request; include a missing-heading
  diagnostic in the existing index validation path if it can identify declared IDs.
- [prompt] Preserve the distinction between a bounded generic contract model and
  an assertion about every concrete backend event order.
- [agent] Resolve which public caller can create a questioned state before proposing
  another probe; retain dismissed traces without inventing deferred findings.

Validation: text only; docs-check and diff checks recorded in the terminal handoff.
No production edits, builds, tests, mutation replays, new audits, pushes or cleanup.
