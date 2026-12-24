# Self-review: filing the PC's tools batches 5 to 9 lessons

- **Date:** 2026-12-23
- **Task:** file the section 7 texts of five Windows-PC tools self-reviews into
  `.claude/` (documents only), and close the list in `plan/briefs/windows-pc-notes.md`.
- **Plan item:** none (a lead brief; the list was the notes' "Fixes in files the PC does
  not edit").
- **Branch:** `worktree-agent-a48a8b5c540bc1ba6`, commit 8cc672fe2; merged as a1492216f,
  pushed with e80852a47.
- **Merge notes:** a clean merge; the lead reported no fixes.

## 2. Process

The order worked: merge main, read the five section 7s in one `awk` call, check each cited
option in the tool's source, then edit. Two things I would do differently:

- I placed one text (merge-worker's "grep `tools/` when a tier's coverage changes") in
  step 2, renumbering, because the self-review said only "the merge". Then I moved it to
  step
  1. Reading the step's subject before placing a line would have saved that edit.
- I ran `rewrap.py --check` only after all the edits. It then flagged old overlong
  paragraphs, and their reflow (vtr-worker.md's footprint paragraph, about 25 lines) made
  the diff noisier than the content. Running `--check` on each target before the first
  edit would have shown what was already over the limit. I could then have decided to fix
  those lines in a separate commit, as `vtr-worker.md` asks ("in its own commit, or in
  yours when it shares a hunk"). Most of them did not share a hunk with my edits.

## 3. Inefficiency

Little time was lost; the session took about 40 tool calls. The costs:

- The brief named `tools/check.py` for collect.py's options, and the measure skill names
  `tools/bench/collect.py`. I looked under `tools/perf/` first, because `insn.py` is
  there.
- I read `mutate.py`'s whole docstring (about 200 lines) to confirm five options.
  `tools/mutate.py --help` or a grep of `cli.py` for `add_argument` would have been
  enough.

## 4. Rework

- The merge-worker line above was moved once, because I had misread where the self-review
  meant it to go.
- The batch 8 text suggested `tail --pid`, but `tools/wait.py --pid` exists (capped at
  100 s a call). I filed `tail --pid` as a background job, because a background job gets a
  completion notice, but I did not mention `wait.py`. The two now sit unreconciled: the
  worker brief names `tail`, and `tools/README.md` names `wait.py` for the same purpose.

## 5. The work product

- The notes paragraph names the commit by its subject, because the id did not exist when I
  wrote it. A one-commit brief that asks for its own id cannot be met. A follow-up commit,
  or the lead writing the merge id, would be cleaner.
- The `tests.md` "Running" list is now 12 bullets of option reference (`--quiet`,
  `--estimate`, `--rerun-failed`, exit codes). Most of that duplicates `mutate.py`'s
  docstring. A shorter rule ("`mutate.py --help` for the options; these four matter")
  would age better. It is not worth doing now.
- I left 11 overlong paragraphs in `windows-pc-notes.md`, outside my section, so the
  `--check` on that file still fails.

## 6. Scripts and tools

- **`rewrap.py --check` over several files.** I looped it over seven files in the shell.
  `rewrap.py --check --changed` probably does this; I did not try it. Its `--help` does
  not say what `--changed` compares against.
- **Checking that a proposed text is already filed.** I grepped for key phrases by hand.
  Proposed script: `tools/lessons.py pending SELF-REVIEW...`. It would extract each
  backticked option or path from section 7, grep `.claude/` for it, and print one line
  per text: `filed: FILE:LINE` or `absent`. That would have replaced my first three greps.
- **Checking that cited options exist.** Proposed script: `tools/check-deps/options.py
  FILE`. It would list each `tool --option` pair cited in a Markdown file whose tool has
  no such `add_argument`. It would have caught measure's stale `--cpu` claim
  automatically. Today `docs_check` checks paths only.

## 7. Instructions

- **The brief:** "replace that section's entries with one line saying they were filed
  (commit id)" is incompatible with "Commit as one coherent commit" (see 5).
- **The notes' list:** for batch 6 it named two texts, while section 7 had four. The
  brief's "For each proposed text" covered the rest, but it left me to judge which
  observations count as proposed texts.
- **`vtr-worker.md`:** "Run `tools/check-deps/docs_check.py`" is the documents-only rule.
  It does not say to run `rewrap.py --check` before editing, which would have prevented
  the reflow noise in section 2.

## 8. Recommendations

- **prompt:** a brief that asks for a commit id in the changed file allows a second
  commit, or asks for the subject instead.
- **agent:** in vtr-worker.md's documents-only bullet, add "run `tools/lint/rewrap.py
  --check` on each target before the first edit; fix old overlong paragraphs in a commit
  of their own".
- **rule:** reconcile `tail --pid` (vtr-worker.md, "Background jobs") with
  `tools/wait.py --pid` (`tools/README.md`): name one for a job that outlives 100 s and
  the other for a short wait.
- **script:** `tools/check-deps/options.py`, a check that each `tool --option` cited in a
  document exists in the tool's argparse definition (`plan/tools.md`, bucket G).
- **script:** `tools/lessons.py pending`, the filed or absent status of each section 7
  text (bucket O or N).
- **code:** rewrap the remaining overlong paragraphs of `plan/briefs/windows-pc-notes.md`
  when neither lead is editing it.
