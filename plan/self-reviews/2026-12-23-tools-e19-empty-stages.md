# Self-review: E19, the last line's stages that pass with nothing done

- Date: 2026-12-23
- Task: fix `stage_standalone`'s target name and ledger; make it and the fuzz, format,
  tidy and packages stages refuse to pass vacuously (tools only, no builds)
- Plan item: `plan/tools.md` E19 (and G21 in passing)
- Branch: `worktree-agent-a0601dacace4546e7`, final ab764398b; merged as 22ea3fffb
- Lead's notes: merged and pushed with no fixes reported.

## Process

- I read `run.py`'s stages, the test file and `vtr.cmake`'s `vtr_library` first, then
  looked at real data in main's `build/standalone/*` (`ninja -t targets all`) before
  designing the refusal. That data decided the design: `src/` alone misjudges unwind,
  aarch64, cortex_m and riscv, which have sources and are header-only on a host. Next
  time I would do that data look first, before reading `_vtr_manifest`, since the
  manifest turned out to have nothing usable.
- I wrote the E19 plan entry myself before main filed its own E19. The lead's message
  arrived after I had drafted it; I discarded my draft (`git checkout plan/tools.md`)
  and ticked main's. Merging main before touching the plan, rather than only before the
  report, would have saved the draft.
- The tests ran within seconds of each edit; the mutation run (18 entries) took under
  a minute in the background. That order worked.

## Inefficiency

- Little build waiting (none allowed). The main waste was the plan draft above, and
  reading the whole E19 entry on main only after the merge: it named the
  `interop-runner` stage and G21, which my first commit had not considered. One of
  those (G21's `--help`) then needed a second code commit and a second mutation run.
- The sweep over the stale standalone trees needed a one-off shell loop with an
  embedded Python call per component (the manifest's dir lookup); the first attempt was
  refused because it ran `git` against the main checkout from inside the worktree.

## Rework

- Plan entry written twice (cause: main filed E19 while I worked; I had not re-read
  main's plan before writing).
- `package_test.py --help` added after the first commit (cause: G21 was named in main's
  E19 text, which I had not read; the brief listed "packages" but not G21).
- The wrapped overlong lines went into the feature commit instead of their own (cause:
  I edited them before thinking about the split; `git add -p` is not available). Named
  in the message.
- A test asserted `assertIn(str, list)` on output lines and failed once; trivial.

## The work product

- `standalone_target()` uses two independent signals (objects from `src/` in the
  configured tree, and `src/` sources without `HEADER_ONLY` in the CMakeLists text).
  The `HEADER_ONLY` text match is crude: a comment containing the word would exempt a
  library. A manifest field (`"compiled": true`) written by `vtr_library` would be
  exact; it costs a CMake edit and a reconfigure of every preset. Worth doing when
  `cmake/vtr.cmake` next changes for another reason, not now.
- The fuzz sidecar check can falsely fail on a target configured and removed before it
  was ever built; the message says how to recover. Acceptable.
- The repaired standalone stage has never run on a real tree. Its first run is the
  real test; a library that never compiled standalone since 9165c5bd0 may fail there.
- Test file layout is fine: a new `test_ci_run_stages.py` beside `test_ci_run.py`
  keeps the command-line tests separate from the stage fixtures.

## Scripts and tools

- `ninja -t targets all` over every `build/standalone/*` tree, classifying each library
  as built, header-only or refused, was a hand loop. A `run.py status --explain
  standalone` (or `tools/ci/standalone_probe.py`) printing, per pending library, the
  target it will build or why it is header-only, from existing trees and without
  building, would have answered the design question in one command and would let the
  lead check the stage before a last line.
- `mutate.py --only branch` and `--only new` worked as documented; no complaints.

## Instructions

- The brief said "Add the item to `plan/tools.md` group E as done (E19)", while main was
  about to file E19 itself; the lead's mid-task message corrected it. A brief that
  names a plan number another branch is filing could say "merge main first; tick it if
  it exists".
- `.claude/rules/tools.md`: "Run `py_lint.py FILE` before editing a file's docstring:
  lines already over the limit are flagged once the file is touched." It applies to any
  edit, not only docstrings: run.py had 19 overlong lines that blocked its lint the
  moment I touched it. The rule could say so, and say to wrap them in a commit of its
  own first.
- The worker file says the old-defect fix goes "in its own commit"; with no
  interactive `git add -p`, that means doing it before any other edit. Saying "first,
  as its own commit, before the work's edits" would make the order explicit.

## Recommendations

- rule (`.claude/rules/tools.md`): run `py_lint.py` on every Python file before its
  first edit, and wrap pre-existing overlong lines in a commit of their own first.
- prompt: a brief citing a plan id another branch may be filing says "merge main before
  writing the plan entry".
- script: `standalone_probe.py` (or `run.py status --explain standalone`): per library,
  the target to build or the reason it is header-only, from configured trees.
- code: a `compiled` field in `vtr-manifest.json` from `vtr_library`, to replace the
  `HEADER_ONLY` text match in `standalone_target`, the next time `cmake/vtr.cmake`
  changes.
- prompt/owner: decide whether an `interop-runner` stage with every case skipped may
  pass the last line (open sub-item of E19).
