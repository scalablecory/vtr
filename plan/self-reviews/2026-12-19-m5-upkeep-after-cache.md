# M5 upkeep after the trace-cache batch

Date: 2026-12-19. Task: fresh upkeep after eight worker merges; standing upkeep
pass in plan/upkeep.md. Branch: codex/m5-upkeep-after-cache. Audit commit:
693f74f7. Lead merge: 2d0258b2, no conflicts or lead fixes; post-merge dependency
check passed in 91 s. Main 7e491151 was merged before this review.

## Process

Metadata-only linux-gcc configure came before compliance. That checked actual
ctest names without building targets or producing provisional missing-name noise.
Reading ci.sh first established that deps already runs source lint (including
size), decisions, indexes and document checks. Reusing those results avoided
duplicate scans. A future pass should read that stage composition before choosing
individual commands, and preserve the command-to-scan mapping in its report.

The audit changed only its trend record and a misleading unit label. Its checking
window, 10:30:45 to 10:33:19 UTC (2 min 34 s), included reading, configure, scans,
interim recording, main merge and its document check. It excluded final record
editing and commit verification. This bounds elapsed checking honestly without
pretending it is CPU time or that final editing happened before the timestamp.

## Inefficiency

The first combined instruction read produced truncated output, and the worker
file was read again in a later bounded request. Coverage also printed every
component when only the all row was needed; the returned output was truncated,
although the all row was present. Several short session polls bought no new
information while deps was running. Longer bounded waits and one final log read
would reduce tool traffic without delaying useful editing.

## Rework

An initial JSON count summed characters of string entries rather than counting
ratcheted files. Inspection of the JSON shapes corrected that before reporting:
the historical lint columns are files per check, not findings. The corrected
label now agrees with 294/291/726/62. Release columns similarly count held
components, except known entries; 464 is the separate total finding count.
One patch used an incorrect context line and failed harmlessly before the next
patch used the actual text. Neither issue changed source or ratchets.

Main moved during the pass. Merging 1969d94f changed only plan documents; a fresh
document check passed. The lead agreed that repeating the unchanged 114 s tool
suite for that merge would add no evidence. Final document and diff checks passed.

## The work product

The trend remains stable: size exceptions, coverage and compliance statuses did
not change. Existing release/comment backlogs, size extractions, ResourceWarnings
and the stale 13h C7 wording remain explicit carry items. This audit grants no
acceptance to proposed decisions 0053, 0054 or 0082, and grants no authority to
delete other worktrees or rename published APIs.

The main-cache snapshot at 10:31:08 UTC on 104c363a correctly recorded KVM's
163 pending units. Later, the lead reported full outer completion in 507 s,
including KVM 163/163 in 102 s, and two successful current-status checks at
1969d94f. Those later results do not retroactively change the interim snapshot.
The lead pushed 1969d94f normally. The later cold GitHub Tidy prerequisite gap
recorded by 7e491151 is separate pending work; this audit implemented no repair
and its local validation is not evidence of cold workflow readiness.

## Scripts and tools

Ad-hoc JSON shape inspection and corrected counting took multiple commands.
A read-only upkeep report command could accept a revision and emit labeled
counts for ratcheted files, individual findings, held components and proposed
numbered records, excluding template.md. It should report data, not change any
ratchet or accept a decision. That would have prevented the initial count error.
The coverage tool could offer an all-row-only report to avoid printing every
component for a trend update.

## Instructions

The upkeep skill says, "Each prints a short result; keep the counts for step 4."
That understates coverage output and does not distinguish historical count units.
Its scan table lists standalone commands even when deps already runs them; the
brief's explicit instruction to avoid duplicate scans resolved that ambiguity.
The metadata-first instruction was precise and prevented repeating the prior
audit's provisional compliance scan. The exact start/end requirement made the
elapsed scope reviewable.

## Recommendations

- Skill: document which upkeep scans deps subsumes and allow recording those
  results once, with their log path and exact units.
- Script: add a read-only upkeep count report with explicit file, finding and
  component labels; exclude the decision template from proposed-record totals.
- Tool: add an aggregate-only coverage report mode.
- Agent: use bounded instruction reads and fewer short polls of silent stages.
- Prompt: keep interim outer snapshots separate from later lead completion and
  cold workflow evidence; preserve the explicit limits on owner authority.

These are proposals only. No recommendation was implemented in this review.
