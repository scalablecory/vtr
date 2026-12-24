# Self-review: filing the PC's 12l usage machinery and tools batches 10 and 11 lessons

- **Date:** 2026-12-23
- **Task:** file the section 7 texts of three Windows-PC self-reviews
  (12l-usage-machinery, tools batches 10 and 11) into `.claude/` (documents only), and
  replace the open entries in `plan/briefs/windows-pc-notes.md`.
- **Plan item:** none (a lead brief; the list was the notes' "Fixes in files the PC does
  not edit").
- **Branch:** `worktree-agent-a6e2afda4b735d7a3`, commits 51efd0ad2 and 072ddc500; merged
  as 43d6b1c5f, pushed.
- **Merge notes:** a clean merge; the lead reported no fixes.

## 2. Process

- The worktree was made at aa98559f7, before the hyperv merge (edcb4d3d5) that brought
  the three self-reviews and the notes' open entries. My first read of the section showed
  only the batches 5 to 9 paragraph, and two greps went by before I looked at `main`'s
  log and fast-forwarded. The brief said "base: main at the latest local commit"; I would
  run `git log -1 main` against `HEAD` as the very first command.
- After that the order worked: one `awk` over the three section 7s, then each cited
  option checked in the tool's source (`gate.py`'s `cmd_gate`, `deps_passed.py`'s
  docstring, `footprint.py`'s `--disasm`, `check.py list --tests async-io`,
  `run_dir.make`, `usage.py`'s `index_body`), then edits.
- Running `check.py list --tests async-io` rather than trusting the review paid: its
  output includes `async-io_footprint`, which the worker file forbids in a `check.py test`
  list, so the filed line leaves footprint tests to the gate. Filed word for word, the
  rule would have sent workers to build images.

## 3. Inefficiency

- The two greps against the stale notes file, and a refused `git -C /home/cory/src/vtr`
  (the isolation guard): a minute together.
- `rewrap.py --check` on the notes file prints 21 old findings each run; I re-ran it once
  just to see whether my paragraph was among them (it was not). A check limited to a line
  range would have answered at once.

## 4. Rework

- One line of `vtr-worker.md` changed twice: my first wording ("a lint failure found by
  the gate costs its deps step again") was wrong, since the gate stops at lint before
  deps. Reading `cmd_gate` once more fixed it before the commit. Cause: I paraphrased the
  review's "still saves the deps step" before re-reading the code path.
- The fourth `vtr-worker.md` edit made a line over 90; `rewrap.py FILE LINE` refilled the
  whole paragraph, so the diff shows nine moved lines for two changed clauses.

## 5. The work product

- The `.claude/README.md` rows for the usage checks are long table cells; acceptable in a
  lookup table.
- The notes file still has 21 overlong paragraphs written by the PC. I did not rewrap them
  (a shared mailbox the PC edits; a rewrap would conflict there). Whether the PC's lead
  wraps at 90 is for the lead to settle with it.
- Batch 10's section 8 (`measure` pointing at `--disasm`) stays unfiled; it is a one-line
  addition worth making in the next filing pass.

## 6. Scripts and tools

- `rewrap.py --check --hunks FILE`: findings only in the paragraphs the working tree
  changed against HEAD (today `--changed` applies to `--selftest-tree` only). It would
  have saved the re-run in section 3.
- A `lessons.py pending` (already L5 in `plan/tools.md`) would have listed the three
  reviews' section 7 texts and which target lines still hold the old text; it would also
  have caught the stale-base problem, since it reads main.

## 7. Instructions

- The brief says "Base: main at the latest local commit (the lead's checkout ...; your
  worktree is from it)". That was not true of this worktree: it was made from an older
  commit. A brief that states its base could give the commit id, or the worker file could
  say "merge main before reading anything the brief cites" unconditionally; today it says
  so only "when the brief says another worker is moving plan files".
- `vtr-worker.md`: "Run `tools/lint/rewrap.py --check` on each file before the first edit,
  and rewrap old overlong paragraphs in a commit of their own" has no exception for a file
  another machine's session writes (the notes file). I made one and reported it; the rule
  could name it.

## 8. Recommendations

- agent (`vtr-worker.md`): merge main first, always, not only when plan files move.
- prompt (`merge-worker` brief): state the base as a commit id.
- agent: exempt the cross-machine notes file from the rewrap-first rule, or ask the PC to
  wrap at 90.
- script: `rewrap.py --check` limited to changed lines.
- skill (`measure`): point at `footprint.py diff --symbols --disasm REGEX` (batch 10,
  section 8).
