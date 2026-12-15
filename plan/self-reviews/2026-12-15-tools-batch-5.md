# Self-review: tools batch 5

- **Date:** 2026-12-15
- **Task:** seven Python tool items from `plan/tools.md` (2026-12-15 headings):
  `plan.py resolve` on a marker-free unmerged PLAN.md; `perf/lock.py` (a dead holder reads
  as free, `status --watch`, `wait PID`); `bench/collect.py` keyed by binary with `--ab`;
  `mutate.py` (`--only` ranges and `new`, `--indices`, `--list --at`, `--ignore-added`,
  `--with-patch` / `needs_patch`, `--since` over several specs); `check.py lint` on
  Python files and `test --plan`; a shared spec-text helper; `footprint.py probe`.
- **Branch:** `worktree-agent-aacc2c3ea70a6fa9f`, last commit before review `36a921c0`;
  merged as `7dda18a1`.
- **Lead's merge notes:** no conflicts; plan, docs_check, indexes and deps ok after the
  merge. Two items filed back: rerun the old `mutate_mutations.json` entries I did not run,
  and the two pre-existing unused imports `py_lint.py` will trip on.

## Process

- I did the items in the brief's order, smallest first. That worked for 1 to 3: each had
  its tests, its spec run and a commit within about 20 minutes. Item 4 (mutate.py, five
  sub-features) should have come last, after the items in other files, or been split into
  its own commits. Its mutation run held the tree's `tools/mutate/` files, so I did
  items 5 and 7 while it ran, which was fine. But item 6 also touches `tools/mutate/` and
  had to wait. That was a second long run of the same spec.
- I read the self-review behind an item only for `check.py lint --changed` Python. I
  should have done the same for `--list --at REV` before I wrote it. My first version
  read the spec with `git show` and made no worktree. The tools batch 4 self-review
  wanted the selection computed in REV's tree, to compare before and after. I rewrote it
  after its tests and six mutation entries had run, which made three entries stale and
  needed a test rewritten.
- I ran each spec right after its tests for items 1 to 3 and 7, as `.claude/rules/tests.md`
  says. For item 4 I wrote about 30 entries at once after all its tests. The one survivor
  (`spec_text` applying changes front to back) showed only at the end, and needed a
  stronger test and a rerun.

## Inefficiency

- **A lost 20-minute mutate run.** I ran `mutate.py --spec mutate_mutations.json --since
  HEAD --quiet | tail -15` under `timeout 1200`. `--since HEAD` reselected every old entry
  whose file (`cli.py`, `spec.py`) changed: far more than the new ones. The timeout killed
  it, and the pipe through `tail` lost every verdict. I should have run `--estimate`
  first (it later said ~32 min). I should also have written the output to a file. The
  rerun with the new `--only new` took about 6 minutes for 30 entries.
- The estimate itself misleads for `cmd` oracles: it guessed ~6 min for 30 entries and ~35
  min for 202. The real cost is the oracle's run time (30 to 45 s for the `test_mutate_*`
  suites) times the entries. Filed.
- A shell redirect to `$O/...` was refused by the hook, as the worker file warns. One
  retry.
- `cmd_test`'s `--plan` test: a `side_effect=dict.get` passed `(preset, name)` as
  `(key, default)`. That cost one debug round.

## Rework

- `--list --at REV`: rewritten from `git show` to REV's worktree (above). Cause: I
  read the item's one line, not the self-review behind it.
- Ten `mutate_mutations.json` entries went stale from my own edits to `cli.py` and
  `spec.py`: their `from` lines gained `with_patch=`, `a.indices` and the `code =` split.
  `--check-spec` caught them, and I fixed them with a computed diff and ten Edits. Cause:
  editing lines that existing entries quote. Running `--check-spec` right after each edit
  of `cli.py` would have shown them one at a time.
- Four entries went stale because my new code duplicated an existing `from`
  (`if p.returncode != 0:\n        last =` in check.py, `if not hits:` and `parts =
  line.split` in footprint.py). I renamed variables to make the text unique. A `from` that
  is unique today can stop being unique when new code copies an idiom.
- My first expected outputs in `test_check_plan.py` (4 steps, not 3) and the probe test
  (2 matches, not 3) were wrong, and the tests caught it. I wrote them from my head, not
  from the tool's output.
- The lead made no fixes after the merge.

## The work product

- `tools/mutate/cli.py` is now about 390 lines and `main` is long. The `--at`/showing,
  `--indices` and `--with-patch` branches each add flags to an already long sequence. A
  split of `main` into "pick the specs", "show" and "run" would read better. It is not
  urgent, since no size rule covers Python.
- `py_lint.py` reads only added lines for length. That fits a tree with 347 long lines,
  but a file named on the command line is checked whole, which surprises for an old
  file. Two pre-existing unused imports will trip the first person to touch those files.
  The lead filed them.
- `lock.py wait PID` needs the PID of the queued run. A background job's PID is easy to
  get, but `lock.py run` could print its PID when it starts waiting, so the caller does not
  need `$!`. Small, and not filed.
- `collect.py --ab` alternates runs. It does not randomize the order. A/B, A/B can still
  favour B if the machine warms up. Acceptable for now.
- `spec_text.rewrite_entry` keeps an escaped value escaped. Before, move_entries wrote
  ASCII and rename wrote raw UTF-8. The two fallbacks now agree on raw UTF-8.

## Scripts and tools

- **`mutate.py --since REV` cost before running:** `--estimate` exists, but its numbers for
  `cmd` oracles are guesses. Proposal: estimate.py takes a `cmd` oracle's last time from
  its baseline (recorded in `build/mutate/times.json` by each run), so `--estimate` says
  "202 entries, ~2 h" before an agent starts. Filed.
- **Verdicts on disk:** a run writes each verdict line to `build/mutate/last-run.txt` as
  it goes, so a run killed by a timeout or a pipe keeps its results. That would have
  saved the 20-minute rerun. Filed.
- **Stale entries after an edit:** I ran `--check-spec` on five specs four times. A
  `check.py lint --changed` already does this for touched specs. Running it after each
  edit of a quoted file would have been the right reflex.
- **Fixing stale entries:** I computed the new `from`/`to` pairs with a scratch Python
  script and then made ten Edits by hand. `mutate.py --check-spec --suggest` could print,
  for a stale entry, the line in the file that is most like its `from` (difflib), which
  covers most edits.

## Instructions

- The worker file: "While only `mutate.py` runs, leave alone the files its spec mutates and
  the sources its oracles build or read; other files are free." This was right and
  workable. I edited check.py, footprint.py and the plan during mutate runs without
  trouble.
- `.claude/rules/tests.md`: "Write and run each entry right after the test it proves". For
  a CLI with several sub-features in one file, this is awkward. Each run reruns a
  45-second oracle. `--only new` now makes it cheap, and the rule now names it.
- The brief said "Report briefly". My report was long, because the worker file's report
  list asks for each spec, each test file and each shared file. The two instructions
  pull apart. A short report with a pointer to the plan ticks would do for a tools batch.

## Recommendations

- [script] `mutate.py` writes verdicts to a file as it goes (filed).
- [script] `--estimate` uses measured `cmd` oracle times (filed).
- [script] `--check-spec --suggest`: the nearest line for a stale `from`.
- [rule] tests.md: run `--estimate` before any `--since` run, and never pipe a long
  mutate run through `tail`. Send it to a file in the scratchpad.
- [agent] Before writing a tools item, read the self-review it came from (`plan.py find`
  gives the heading; `plan/self-reviews/<date>-<slug>.md` has the reason).
- [code] Split `tools/mutate/cli.py`'s `main` when it next grows.
- [prompt] For a tools batch, say what "briefly" leaves out of the worker file's report
  list.
