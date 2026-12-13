# Self-review: phase 13h wave 3, the lint checks (B3, B4, B9, B14, B15, B16)

## Header

- Date: 2026-12-13.
- Task: the lint item of phase 13h's wave 3 (`plan/phase-13h-workability.md`): B3, B4, B9
  with E1's coverage scan, B14, B15 and B16 in `tools/check.py lint`, each ratcheted, with
  B17 messages, a unit test and a mutation spec.
- Branch: `worktree-agent-a1ed7188ae21e2fb0`. Final commit `778d5f3a`, fast-forwarded
  into main.
- The lead's merge notes: no conflicts and no fixes. On main, `source_lint.py --all` is ok
  on 1,312 files, and so is `size_check.py`. The lead tells the three running workers
  about the ratchets. The `.clang-tidy` `HeaderFilterRegex` fix becomes a 13h sub-item
  with its own ratchet.

## Process

What I did, in order:

1. Read the plan item, the recommendations table, the AW chapters and `.claude/rules/code.md`.
2. Started the B15 tidy sizing in the background.
3. Prototyped B4's regex in scratch.
4. Wrote `cxx.py` and `source_lint.py` together.
5. Surveyed the whole tree for each check, then tuned the heuristics.
6. Wrote the tests, then recorded the ratchet, then wired it into `check.py` and `ci.sh`.
7. Wrote the documents.
8. Merged main, recorded the ratchets again, and stopped the tidy run.

What I would change:

- **Plan the tidy sizing as a sample, not a full run.** The question was "is the backlog
  tens, hundreds or thousands?", and it was settled within the first 50 translation
  units: thousands for `readability-identifier-length`, about zero for
  `readability-non-const-parameter`. I started a full run (558 TUs, 2 jobs, about 3
  hours on a machine at load 24) without deciding beforehand what result would change
  the plan. It ran 55 minutes, did 29%, and was stopped.
  - The right plan had two steps. First, a stratified sample of about 60 TUs: every
    component's `src/*.cpp` plus one test TU per header-only component, about 15
    minutes. Then a full run only for the check I meant to enable
    (`non-const-parameter`), because enabling it is the step that needs completeness.
  - That run should be keyed to the current tree. Main's database was stale: 35 errors
    for `vtr/barrier/dma.hpp` not found.
  - In the end, the full-run decision is the same as the sample's, and the full run is
    still owed.
- **Survey before writing the checks' message text.** The survey script I wrote in step 5
  (counts per check, random samples) found every heuristic flaw:
  - B16's false positives;
  - empty register structs counted as types;
  - byte pointers counted as out-parameters.

  I should have written it first, against a throwaway scanner.
- **Merge main before recording the ratchet.** I recorded at my base, merged, and found 23
  failures from A5's merged work. Then I had to empty both JSON files and record again.
  Recording after the merge would have done it once.

## Inefficiency

- **The tidy run:** 55 minutes of two cores for a number a 10-minute sample gave. The
  machine was already at load 24 with other workers.
- **The first whole-tree survey took 58 s.** The cause was a profile I should have taken
  first:
  - `blank()` ran six times per file, because `Source`, `functions()` and `measure()`
    each blanked again;
  - `_matching_brace` scanned linearly from every brace;
  - `local_reach` was O(declarations x lines).

  After caching and precomputing, it is 13 s of CPU, and 5 s wall with a process pool.
  Four survey reruns at 30 to 60 s each cost about 3 minutes.
- **One `pkill -f` killed my own shell.** I used `pkill -f "b15-lint/run_tidy.py"`, and the
  pattern also matched the bash command that contained it (exit 144). I recovered by PID.
  The worker file already says "stop only processes you started, by PID". I should have
  taken the PID from `pgrep` first.
- **`ci.sh deps` took 151 s**, most of it the first configure of linux-gcc in a fresh
  worktree. That was unavoidable.

## Rework

- **B16 rewritten.** The review's draft ("a third-person verb above
  `using`/`struct`/`enum`/`concept`") flagged 22 correct comments, for example "Appends
  to a fixed buffer" above `class writer`. The cause is a wrong assumption: A3 had already
  moved the real strandings, so every hit left was a type comment in verb form. I
  replaced the draft with a corroborated rule: the verb names an uncommented function at
  the same scope just below. Today it finds nothing, so it guards only against
  regressions.
- **Unit tests written on a false premise.** Eight first-run test failures were my tests,
  not the code:
  - A `// header` line directly above the declaration under test counted as its comment.
  - The body-share fixture was under 50%.
  - The issue order of a line had been reversed.
- **One edit broke the size scanner.** It ended `blank()`'s `if/elif` chain early. I
  caught it on the next Read, before running anything.
- **Two surviving mutants:**
  - The const-reference exclusion in `out-name` was redundant with the anchored regex, so
    I removed it.
  - B16's same-scope condition had no test, so I added one.
- **The ratchets were recorded twice** (see Process): once at my base, once after merging
  main.
- **The plan sub-item kept a `TIDY_RESULT` placeholder across two commits** until the
  sizing was in. A placeholder in a plan file passes `docs_check.py`. Nothing catches it.

## The work product

- **Per-finding entries against a per-file count** (the lead's question).
  - The ratchet is about 310 KB with about 7,000 items, one JSON line per file. Two
    workers who change findings in different files touch different lines and merge
    cleanly. Two who change the same file conflict on that file's line.
  - With a per-file count the conflict would be the same line, but the resolution would
    be wrong in both directions. Git cannot add the two sides. A hand-picked number
    either holds a finding nobody fixed or lets a new one in silently. And a count cannot
    say which finding is new, so B17's "file:line: this one" message would be lost.
  - Per-finding items also conflict on the same line. But after `--prune` on the merged
    tree they settle on their own: take either side, then prune drops whatever is fixed.
  - What actually reduces conflicts:
    1. Resolve a conflicted ratchet by taking main's side, then running `--prune`. The
       ratchet should be treated as regenerable from the tree in the shrink direction.
    2. Split `ratchet.json` per check (`history.json`, `short-name.json`, ...), so a
       worker editing comments and one renaming locals do not touch the same file.
    3. Possibly keep the ratchet per component, beside the component, so it moves with
       a header split.

    Worth doing: (1) now as a line in `merge-worker`, (2) when the first conflict
    happens.
- **The size of `short-name` (about 5,000 items).** It probably asks too much. It includes
  tests and 880 `l`s. Excluding `tests/` from the parameter part, where "public" means a
  test fixture's header, would cut about 900 items. That scope choice should have been
  put to the lead rather than recorded silently.
- **Re-baselining has no tool.** It took a hand Write emptying the JSON, then `--record`.
  If main moves again before a ratchet lands, the lead repeats this by hand. A
  `--record --at-landing` mode refused once the file is committed on main would be
  safer, but it is hard to check. Not worth doing now.
- **The `cxx.py` scanner** (about 360 lines) duplicates part of `size_check.functions()`'s
  head classification, through private names (`size_check._FUNC_TAIL`, `_NAME`). The two
  should become one module: `tools/lint/cxx.py` holding `blank()` and `functions()`,
  with `size_check` importing it. Worth doing with B13, which touches both.
- **B9's misreads have no escape.** A `known` list like `check-release/ratchet.json`'s
  is the obvious next step once someone hits one.

## Scripts and tools

- **`survey.py` (scratch), run six times.** It reports counts per check plus a random
  sample of findings for one check, with no ratchet. Propose `source_lint.py --survey
  CHECK [N]`, printing counts and N sampled findings from the whole tree, about 20 lines
  of output. It is the tool for tuning any new heuristic check, and it would have saved
  the scratch script and its edits.
- **The tidy sizing script (scratch).** Propose `tools/lint/tidy_size.py --checks A,B
  --sample N`. It would:
  - pick a stratified TU sample from the current linux-clang database;
  - run under `nice` with 2 jobs, and refuse a stale database (any file newer than
    `compile_commands.json`);
  - print distinct warnings per check, the top names, and the projected tree total.

  This is the planned sample the Process section asks for.
- **`mutate.py --spec` was fast and clear** (48 mutations in about 40 s with a `-f`
  oracle). No gap there.
- **`check.py lint` had no way to run the source checks alone**, apart from going through
  `--format-only`. That is fine now that `source_lint.py FILE` exists.

## Instructions

- **The lead's brief:** "Run the B15 tidy sizing once, in the background, and not beside
  another tidy." It said how to run it, not how much to run. Nothing in the brief or the
  `measure` skill says that sizing a backlog is a sample question. A line would have
  saved the run: "a sizing run answers an order of magnitude: sample, don't run the
  tree".
- **`vtr-worker.md`, "Before you report, merge main into your branch":** correct, but for
  a worker who records a ratchet, the merge has to come before recording, not only before
  reporting. Nothing says so.
- **The review's B16 text was taken as the spec.** In practice it was wrong for a tree
  where A3 had already run. The rule "Instructions can be wrong: fix one that fails in
  practice" applied. I recorded the narrower rule as a sub-item, but did not edit the
  review's recommendation, since reviews are records.
- **`CLAUDE.md` asks "Stop only processes you started, by PID".** Followed after the fact.
  `pkill -f` matching its own shell is worth a line in `tools/README.md` beside
  `wait.py`'s `--match`, which has the same trap and already skips itself.

## Recommendations

1. **skill (`measure`) or prompt:** a backlog sizing is a stratified sample with a stated
   decision threshold, never a full tree run. A full run happens only for a check about
   to be enabled, against a fresh database.
2. **agent (`vtr-worker.md`):** a worker who records a ratchet or baseline merges main
   first and records after the merge.
3. **skill (`merge-worker`):** to resolve a conflicted `tools/lint/ratchet.json` or
   `tools/size/exceptions.json`, take main's side and run `--prune` on the merged tree;
   never hand-merge counts.
4. **script:** `source_lint.py --survey CHECK [N]`, and `tools/lint/tidy_size.py`
   (sampled, refuses a stale database).
5. **code:** split `ratchet.json` per check when it first conflicts. Move
   `blank()`/`functions()` into `tools/lint/cxx.py` with B13. Consider excluding
   `tests/` from `short-name`'s parameter part (about 900 items); that is the owner's
   scope call.
6. **rule (`.claude/rules/plan.md`) or check:** no placeholder token (`TODO`, `TBD`, an
   all-caps marker) in a plan file's text. `docs_check.py` could catch `[A-Z_]{6,}`
   outside code spans.
