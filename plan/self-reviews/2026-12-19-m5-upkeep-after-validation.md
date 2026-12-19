# M5 upkeep after the validation-tool batch

Date: 2026-12-19. Task: documentation-only upkeep audit, plan/upkeep.md E3.
Branch: codex/m5-upkeep-after-validation. Merge: 3c8aad28.
Lead notes: no conflicts, code changes or lead fixes; plan check passed. Postmerge
deps passed in 96 s (/tmp/vtr-m5-upkeep-validation-merge-deps.log). Outer remains
pending and push is held.

## Process

Reading the dependency-stage composition first prevented duplicate source/size,
decision, index and document scans. The audit waited for the lead's dependency run
before starting its own; it did not run separate full unittest discovery. Metadata
configure preceded compliance, so its zero-problem result included ctest-name checks
without a provisional missing-name run. No build targets were requested.

The audit retained the supplied main-cache snapshot at revision
019808f81ad830d5d4b061805a5d10c2eb51660b, captured at
12:04:15.814478 UTC, exit 3. Its six noncurrent runtime stages were recorded separately
from the newer successful dependency check. This distinction should remain explicit
in future audits of isolated worktrees.

## Inefficiency

The initial combined instruction read exceeded the output bound and was truncated.
Smaller reads by section would have avoided the subsequent narrow rereads. I also
looked for build/ci instead of reading the known build/ci-logs location directly.
Several short session polls bought no new information; one longer bounded wait
would have reduced tool traffic while still allowing progress updates.

The reported 12:05:00–12:07:24 UTC window (2 min 24 s) covers metadata setup, scans,
initial notes, the up-to-date main merge check and first document check. It excludes
earlier instruction reading/worktree setup and later final recording, document
verification and commit work. Future reports should choose the window before the
first instruction read if they intend to represent the entire audit session.

## Rework

The truncated read required narrower rereads. No scan needed a corrective rerun:
metadata was present before compliance, ratchets were unchanged, and no generator
repair was indicated. The final document scan was repeated after final notes changed;
that repetition verified the changed document rather than duplicating source scans.
The lead reported no merge fixes or failed postmerge checks.

## The work product

The single-file record preserves explicit units, the unchanged baseline counts and
the distinction between this audit branch and unrelated worktrees. It carries the
existing gaps without promoting implementation claims or duplicating phase12g's cold
CI prerequisites. No code, API, scope or ratchet change belongs in this commit.

## Scripts and tools

JSON counting was sufficient for this pass but required an ad-hoc Python expression
to distinguish files, findings and components. A future upkeep-counts command taking
the ratchet paths and emitting these labeled totals would remove that manual step.
The stage wrapper's compact output required a second read of build/ci-logs/deps.log
to collect test counts and warnings; printing the full-log path on successful runs
would make this lookup easier. These are recommendations, not implemented tools.

## Instructions

The brief's instruction to read current dependency composition and reuse covered
scans was effective. The worker rule, "Bound the rest of your reading", should have
guided the initial instruction reads too; the failure was my oversized combined
read, not a need for more mandatory reading. The skill's "Record a start timestamp
before checking" permits the scan window used here, but an explicit distinction
between checking time and entire-session time would make future reports comparable.

## Recommendations

- Agent: split instruction reads into bounded sections at the outset.
- Prompt: define whether the timing budget includes instruction reading and setup.
- Script: consider labeled upkeep ratchet totals, keeping findings distinct from files.
- Script: include the full stage-log path in successful compact CI summaries.
- Agent: use a longer bounded wait for a running dependency suite while doing useful
  independent document work, instead of repeated short polls.
