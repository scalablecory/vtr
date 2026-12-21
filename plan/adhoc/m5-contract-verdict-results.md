# M5 contract verdict results

2026-12-20, codex/m5-contract-verdict, base checked main41e44212. Documents-only
verdict decided by the lead under the active M5 delegation after concrete proposal
d31955e7/faca0361; no runtime source adoption or implementation claim.

Decision 0119 supersedes 0053/0054 while preserving all numbered item identities.
It rejects the measured tokenless replacement, adjacent/parser/slop adoption and
tested universal counted-table representation. General byte_stream and current
local-token io::stream APIs remain, including caller-kept immutable borrowed writes,
arbitrary ordered outstanding writes issued on call, terminal reuse and span slicing.
Source-bound optional read, release waiting, root binding and independent mutable
receive parts remain open M5 requirements. Successful completed-read dropping is
allowed; positive data-drop/release/reuse verification remains open. Pending and
completed-but-unresumed coroutine guards stay. Unsupported experiment holes are
answered boundaries, not implemented mechanisms. Existing main repairs stay; rejected
off-main conditional repairs/table documentation are inapplicable without import.

Current HTTP detach prose is corrected independently of prototype rejection. Its body
lease does not retain head storage in the request arena. Header changes are three
comment lines replaced by three comment lines; direct comparison proves equal total
line counts and identical non-comment lines. README/CHANGELOG align. CLAUDE.md and
ARCHITECTURE.md distinguish lease-owning operations and caller-kept borrowed writes;
the draft architecture override table points to 0119. No unrelated map prose changed.

## Validation and boundaries

- Formatting/source: check.py lint --fix --format-only on server.hpp passes, one file,
  zero rewrites, source0.0s, command4.91s including two touched mutation-spec checks.
  Header reread afterward; no source tokens changed.
- Standalone header probes: tools/probe.py on the one-line server.hpp include and main,
  --no-run --cxx gcc and --cxx clang, nice5; actual exits0, external0.67/0.93s. No
  backend/library target build, runtime test or performance capture. This is syntax
  verification, not shared-contract implementation proof.
- decisions.py check:108records pass. indexes.py write/check decisions pass.
  readme_image.py sources passes. docs_check.py rows/links/paths/ticks:0problems.
  git diff --check passes. Explicit comparison confirms 0053/0054 numbered identities.
- The governs --write tool sorted23records; unrelated generated sorting was reverted
  through exact reverse patches. Only required record changes remain. The scratch
  deletion initially caused docs enumeration to fail because it was unstaged; staging
  that deletion and rerunning gives0problems. These are process errors, not evidence
  failures or incomplete successful checks.
- Tests, mutations and QEMU: none, text only. Component gates/outer/last-line and new
  performance batches: not run, as authorized for this documents-only scope. Previous
  complete repair proofs were neither overwritten nor replayed.

Exact changed phase: plan/phase-11b-io-model.md only. Decision and review indexes updated; no registry,
library dependency, new runtime API, matrix, upkeep item or code copied/adapted.
At the no-jobs handoff the lead regenerated PLAN.md, checked it successfully and updated
manual phase11/11b status rows: verdict recorded, adoption still open. The lead refreshed
the review index after the PRV03 disposition and checked all indexes successfully.
History/milestones are unchanged; phase/M5 completion is not claimed.

The durable proposal supplies actual callers, supported source types and notification
gaps. Canonical reports stay on the preserved immutable review refs, including
`git show e6e84d11:plan/adhoc/m5-http-comparison-results.md`; no frozen trees or artifacts
were edited. Current main PRV01/04, PRV02 and native integration reports retain their
precise existing proof boundaries, including historical metadata limitations.

No jobs live. No push, cleanup, sessionstore, outer or last-line changes. Lead review,
merge/check/push, same-author self-review and filed lessons precede the next bounded
source/contract implementation unit. Remaining M5 implementation work continues there.
