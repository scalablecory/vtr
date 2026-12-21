# M5 contract verdict self-review

Date: 2026-12-20. Task: phase11b explicit 0053/0054 verdict and resulting contract.
Branch: codex/m5-contract-verdict. Reviewed final ca52b2ed; lead merged without
conflicts/runtime fixes as79e3f66d0f94ff64a9141a59fe5cc47ab4c06648. Lead deps passed
actual0/106s and push passed actual0. Checked main merged before this review.
Lead handoff corrections included PLAN regeneration/manual11/11b status rows, review
index PRV03 closure and precise caller ownership wording; final ca52 includes them.

## Process

Inventory before choosing a contract was useful: main already supplies borrowed writes,
HTTP selects the opposite adapter direction from simulation, and pool release hooks do
not provide a universal wait capability. The concrete proposal let the lead reject
measured mechanisms while preserving unmet owner behavior. I would separate historical
experiment status from current adoption requirements earlier, so the first phase edit
does not retain sentences saying completed off-main work was never built.

## Inefficiency

Broad report reads exceeded output limits; targeted sections would have preserved more
usable evidence per read. governs --write rewrote23records, mostly sorting unrelated
Governs paths. I reverted unrelated changes through exact reverse patches, adding
avoidable work. The first reverse-patch construction misread reversed diff paths and
failed without edits; the corrected patch succeeded. No builds or experiments replayed.

## Rework

The lead caught the stale review index after PRV03 was ticked: my decision-index check
alone missed a docs-only review-state transition. Run indexes.py write reviews when
changing that tick, before the first complete metadata handoff. I also ran docs-check
after deleting the tracked scratch plan but before staging its deletion; enumeration
failed, then passed after staging. Both are existing rules I should have followed.

My ownership prose said borrowed writes keep bytes alive, which could imply automatic
retention. The final wording states callers keep bytes immutable and alive through
terminal completion. The lead also requested architecture-map alignment, immutable
report lookup examples and actual rejection statements instead of stale future actions.

## The work product

Decision0119 distinguishes accepted requirements from implementation still open, keeps
0053/0054 numbered identities, and preserves valid negative and positive historical
evidence. The proposal records actual source notification limits rather than selecting
an unverified acquire API. No runtime change was needed. The next complete unit must
design release waiting and shared source/backend proofs; this verdict is not that proof.

## Scripts and tools

Use indexes.py check without a name for the final metadata snapshot; it would have
detected the missed reviews index. A scoped governs mode taking record numbers and a
check/diff option would avoid unrelated normalization during a single-record addition.
Existing decisions.py check already verifies coverage; no new tool is needed for that.
A small comment-only comparison helper taking base/path could report line-count and
non-comment equality without another ad-hoc Python command; this is optional convenience.

## Instructions

The brief's lead-owned generated-file handoff was correct, but final reports need to
describe the final handoff state after lead updates, rather than retain the worker's
earlier PLAN-pending statement. The report was corrected before merge. No new approval
rule or runtime restriction is warranted. The quoted ownership rule's old blanket
“no ... borrowed view held across co_await” conflicted with binding borrowed writes;
the accepted map edit now requires guaranteed backing lifetime instead.

## Recommendations

- Agent: refresh the review index immediately after a finding's plan tick changes,
  including documents-only disposition work; finish with all-index checks.
- Script: consider record-scoped governs normalization to avoid unrelated sorting.
- Prompt: retain explicit source/caller inventory and representation-versus-behavior
  separation in the next source-wait brief.
- Agent: stage tracked scratch deletions before scans that enumerate git ls-files.
- Agent: make final result prose reflect lead-generated metadata already included in
  the final commit; keep the no-jobs boundary explicit without repeating proof runs.

Recommendations only. No runtime, tests, builds, measurements or cleanup in this review.
