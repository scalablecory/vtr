---
name: upkeep
description: A standing clean-up pass over the vtr tree by a session that did none of the recent work - run the drift scans, regenerate what is generated, fix what is mechanical as pure moves in commits of their own, record the scan counts as a trend, and report what needs the owner. Use after each batch of five to ten merged worker branches, before a milestone, or when asked for upkeep or clean-up.
---

# The upkeep pass

The session that wrote code does not see its own duplication or drift, so this pass
runs in a fresh session. It changes no behaviour. Its budget is the
outer tier's twenty minutes of checking (the scans; a fix's own tests and gate are extra
and reported apart): what does not fit carries over to the next pass, recorded as such.

## 1. Run the scans

Record task entry before preliminary reading, checking start, the final scan's end,
and the final record/commit verification's end. Report both the checking window and
total elapsed time, stating what each includes. Inspect report/JSON keys, value types
and lengths with bounded queries before deriving counts; do not dump large ratchet
payloads. Preserve each scanner's units. In a fresh worktree, configure linux-gcc for
metadata before compliance: without its test manifest, missing-name findings are
provisional and ctest names are not checked. This configure builds no targets.

Persist the start and final-scan timestamps in the audit record. The worker reports
its final record/commit-verification end and total elapsed time in the handoff; the
lead appends those values during integration. Label later lead checks separately.

Read the current dependency-stage composition before choosing separate scans.
`ci.sh deps` already runs source checks (including size), decisions, indexes and
document checks. Record those results once, with their log path and units; run a
covered scan separately only when a change or failure justifies it. Some reports,
including coverage, also print component rows; retain the totals needed below.

| Scan | Command | Count to record |
|---|---|---|
| Size rule | `tools/size/size_check.py` | failures; entries in `tools/size/exceptions.json` |
| Source checks | `tools/lint/source_lint.py --all`, then `--prune` if it names fixed entries | failures; ratcheted files per check in `tools/lint/ratchet.json` |
| Public API comment coverage | `tools/lint/source_lint.py --coverage` | the `all` row (types, functions, one-line) |
| Dependency rules, links, hooks' self-tests | `tools/ci.sh deps` (reconfigure linux-gcc first if it names files nobody touched) | failures |
| Decision records | `tools/decisions.py check`; `ls design/decisions` against the `proposed` rows of its README | failures; records still `proposed` |
| Compliance matrices | `tools/compliance/compliance.py check` and `summary` | problems; rows per status |
| README and test conventions (`## Files`, `Names:`, headings, test file names, `valid()`) | `tools/ci.sh release`; the backlog is `tools/check-release/ratchet.json` | entries per scan in the ratchet |
| Plan gaps under ticks | `grep -n "partial:\|untested" plan/phase-*.md` (until phase 13h's B7 makes it a check) | lines under a ticked item |
| Ad-hoc branches | `tools/adhoc.py list` | open branches; index and document disagreements |
| Outer tier | `tools/ci.sh status outer` | units not passed at this tree |
| Worktrees and branches | `git worktree list`; `git branch --merged main` | count (deleting them needs the owner's go-ahead, phase 13h's E4) |

Merged-branch counts leave out `main` and the audit's own branch. Also read
`git log --stat` since the last pass for a commit that makes the same edit in three or
more files: those are copies to extract, inside one component, tests and `sim/` included.

In an isolated audit worktree, take the outer-tier snapshot from the lead's
read-only cache, recording its revision and time. Later validation is a separate
observation; it does not replace the recorded snapshot.

The scans that phase 13h's wave 3 and E1 add (component rows, anchors, review ids in
comments, comment coverage, cross-component clones, same-named test structs, uncalled
public functions) join this table when they land; until then, don't approximate them by
hand.

## 2. Regenerate

Run the generators the tree has (`tools/decisions.py governs --write` when `check`
reports a stale Governs line), and review their diff before committing. A committed
generator under `tools/` may write files; a one-off script may not (CLAUDE.md, "Files
through Edit and Write").

## 3. Fix what is mechanical

One commit per fix, each a pure move or deletion where possible, each passing the inner
tier of the components it touches (comments only: the format step and a header
compile, as in `vtr-worker.md`):

- a helper or fake copied into three or more places: extract it, or mark each copy
  "mirrored in `<path>`: change both" and add the extraction to `plan/upkeep.md`;
- a file over its size limit: split it along the banners it already has;
- dead code, and the README lines, comments and index rows that describe what no
  longer exists;
- a ticked upkeep item still open in `plan/upkeep.md`, or done work still unticked;
- a finished phase whose body is still in `plan/phase-*.md`: move it to `plan/done/`.

Not here: a rename or a change of a published header of a released library (D3 to D9 of
phase 13h need the owner's timing), a behaviour change, or a fix that needs a test. Those
go into `plan/upkeep.md` or the open phase as items.

## 4. Record and report

Append one row per pass to the table "Upkeep passes" at the end of `plan/upkeep.md`
(create it on the first pass): the date, the commit, and each count of step 1. The
trend, not the single value, says whether the tree is drifting.

Report: what each scan found, what was fixed (commits), what was left and why, and what
needs the owner (a decision record to accept, a published rename, a deletion).
