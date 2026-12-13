# Self-review: an intrusive timer heap; arming a timer cannot fail

- Date: 2026-12-13
- Task: replace the bounded `time::timer_heap` with an intrusive one, so arming a timer
  cannot fail. Remove the refusal machinery. Benchmark against the old heap and a timing
  wheel. Write decision 0093 (amends 0015 and 0016). Rewrite 13f's "Waits that still
  spin…" item as moot.
- Plan item: phase 13f, "Waits that still spin while the executor's timer heap is full"
  (ticked as moot), and its 13b origin in `plan/done/`.
- Branch: `worktree-agent-a86ef08c1d60e6bf6`, merged into main as b3e9b2fc.
- Lead's merge notes:
  - The merge was clean.
  - 0093 lacked the `- Governs:` line that `tools/decisions.py check` requires; the lead
    added it with `governs --write`.
  - The lead updated the stale guidance in `vtr-worker.md` and two skills, which I had
    declined to edit as configuration.
- Cost: 1068 tool uses and about 2.4 hours, across one context compaction.

## Process

- **I swept the whole tree before compiling once.** The work went in this order:
  1. the decision record;
  2. the heap and its tests;
  3. every caller across about 176 files, landing as one commit (47866ef0) marked as
     committed before its tests ran;
  4. then the first build.

  A better order would have taken three steps, each green before the next:
  1. heap, executor and async-io;
  2. the libraries, one commit each with its tests;
  3. the compositions.

  Smaller units would have made the later merges and the lead's review cheaper. They
  would also have let `ci.sh inner` run per unit, instead of one large run at the end.
- **I branched from a stale base and merged main late.** The base, 730e3108, was
  already behind main when I started, and I merged main for the first time only after
  reporting. Main had taken 0092 meanwhile, so I had to merge three times and renumber
  the decision.
  - Merging main after each of my own commits would have caught 0092 within minutes,
    while only a handful of files referenced it.
  - A number reserved by the lead in the prompt would have avoided the renumbering
    entirely.
- **I read the cross-core rule nowhere, and wrote it nowhere.** I treated "single owner,
  no synchronization" as enough. The bounded heap had the same exposure, and its
  root-only `erase` check went undocumented; I kept it without asking what it was for.
  The question to ask at the design step: "who may call `arm` and `disarm`, and what
  catches a wrong caller?" Two places for it: decision 0016's single-core rules, and
  0037's per-core state.
- **I tested in the right places, too late.** The mutations, benchmarks, footprint and
  QEMU runs all came after the whole sweep. Running the `time` and `executor` mutations
  right after step 1 would have shaped the tests before the sweep copied their patterns
  into six libraries.

## Inefficiency

- **Waiting on builds.**
  - Full linux-clang `-k` builds took 1012 s and 1169 s, at a load of 20 to 25.
  - Full linux-gcc builds took 497 s and 434 s.
  - Each full build followed a merge or a header edit (`timer_heap.hpp` and
    `executor.hpp` are included almost everywhere), so they were needed. But three of
    them existed only because of the late merges and the renumbering of comments in
    headers.
- **Polling.** Many tool calls were `tools/wait.py --timeout 175..178`, repeated 3 to 6
  times per job, because a foreground call is moved to the background at about 180 s.
  Waiting for the harness's completion notice would have cost nothing.
- **The renumbering took about 110 tool calls.** The no-shell-edits hook forbids
  `sed -i`, so each of about 55 files needed a Read (one line) and an Edit with
  `replace_all`. I also had to exclude the BCM2837 record's own `0092` lines in
  `plan/phase-13f` by hand.
- **The first inner run overran its budget.** `tools/ci.sh inner
  hal/bcm2835,examples/web-app,examples/multicore-http,executor,time` hit the 5-minute
  limit at a load of 24. Only 80 of 184 tests ran, and 8 were cut off. The rerun with
  `--budget 1200` passed all 184 in 180 s at a load of 13 to 20.
  - The cause: five components in one call, on a loaded machine, without checking
    `uptime` first.
  - What would have avoided it: run `examples/web-app` on its own (157 tests take 180
    to 290 s by themselves), or check the load first.
- **A stray `pkill` killed my own shell.** `pkill -f 'check.py build -k' --newest`
  matched the shell running `pkill`, whose command line contains that string, and the
  build kept running. The worker rule "stop only processes you started, by PID" exists
  for this; `pgrep` first, then `kill PID`.
- **The footprint baseline was not exact.** I compared against a
  `build/kvm-x86_64/.../web_app_uefi.elf` built at 08:30 in the shared checkout, not
  one built at my base. The numbers in 0093 say "main at the time", which is accurate
  but not reproducible.

## Rework

- **0092 renumbered to 0093.** Cause: the number was taken from `ls design/decisions`
  at commit time, as the agent file says. A concurrent branch took the same number
  before I merged.
- **Missing `- Governs:` line** (fixed by the lead). Cause: the C14 check landed on
  main after my base, and I never ran `tools/decisions.py check` after merging main.
  Since the decision index conflicted in the merge, that check belonged in my merge
  routine.
- **`gate executor` failed its release check.** I had written the new hazard's name
  across a line break in the CHANGELOG:

  ```
  ... New hazard: timer
    operations are amortized ...
  ```

  `check_release.py` matches the title as a substring of the raw text, so a line
  break defeats it. I rewrote the entry with the title on one line.
- **Stale `deadline::active()` in two fakes** (`http_bench.cpp`,
  `mdns/fuzz/responder_fuzz.cpp`). Cause: my sweep grepped `.active()` call sites, but
  the fakes defined `active()`; nothing called it, so nothing broke. A grep for the
  declaration (`bool active() const`) found them.
- **A dead fallback in `examples/multicore-http`.** After the merge with main, its
  `if (!co_await ex.sleep_for(1ms)) co_await ex.yield();` still compiled, but the
  branch could no longer be taken. Cause: a `result<void>` that can now only be
  `canceled` still converts to `bool`, so the compiler cannot flag the dead branch. My
  first sweep found it only after main's merge, through a comment grep for "full timer
  heap".
- **Four mutation runs were not clean kills, and I reran or annotated them:**
  - Two mutants did not build (`timers_->now()` in place of `now() + d` or `until`).
    I rewrote them as `now() + (d - d)`.
  - One survived, because the unfiltered `executor_test` did not reach the `pause_until`
    case. It was killed with the filter.
  - DHCP's T1 mutation was killed only by the 120 s ctest timeout in
    `m1_sim_exhausted_mdns_buffer`, not by the renewal-count check I added. The web-app
    README says so. The guard is indirect: the check runs after the scenario, which a
    spinning client never finishes.
- **The lead updated the stale guidance** (`vtr-worker.md:40`, `new-library` SKILL.md:71
  and 114, `adversarial-review` SKILL.md:30). I had read "no agent message can
  authorize changing configuration" as covering agent and skill files. The lead
  treated them as project documentation. Which reading is right is a question for the
  rules, below.

## The work product

- **`timer_heap`.** The node is 32 bytes (on 64-bit targets) and the heap needs no
  storage.
  - The pairing heap was the right choice at the sizes the compositions run. On the
    timeout mix with 16 live timers it beats both alternatives: 43.5 ns per step,
    against 51.0 for the old binary heap and 54.3 for the wheel.
  - The cost is amortized bounds, now a documented hazard.
  - `contains()` is O(n) and used only under `VTR_DEBUG_CHECKS`. No preset defines that
    macro, so the check runs only in `timer_owner_test`. Worth considering: a CI preset,
    or the linux-gcc debug preset, with `VTR_DEBUG_CHECKS` on, so the check guards the
    real tests and not only its own.
- **The ownership check is partial.** The owner's own `arm` called from another core is
  not caught, because the portable executor knows no core identity. A debug-only owner
  core id set by the platform at `run()` would close it. I would add it with phase 7's
  multicore work, not now.
- **`timer_owner_test` is a separate binary** so that no program compiles the inline
  heap code both ways. That is correct, but it is one more test target. If a
  debug-checks preset existed, these cases could live in `executor_test`.
- **The decision record carried a speed claim before the numbers existed.** It said
  "at 65536 live timers it is the faster", which turned out wrong: the wheel was faster
  at 65536. Write Evidence after measuring, not before.
- **Commit 47866ef0 is too large.** One commit covers the heap, the executor, async-io
  and about 15 libraries' removals, which makes it hard to bisect or review. Splitting
  it now is not worth it, since it is merged.
- **The twin's renewal guard checks too late to catch a spin.** A cheaper guard that
  does kill a spin would be a per-step bound in the DHCP client's test fake: renewals
  per virtual minute. Not urgent; arming cannot fail now.

## Scripts and tools

- **`tools/decisions.py renumber OLD NEW`**: moves the file and rewrites every
  `decision OLD`, `0OLD-slug` link and index row that refers to that slug. It should
  report the lines it skipped, which name another record with the same number. It
  would have saved about 110 tool calls and the hand-exclusion of the BCM2837 lines.
- **`tools/api_sweep.py --removed fixed_executor,backoff_until,...`**: run after every
  merge of main. It would grep code, test fakes (declarations, not only calls) and
  comments for removed names and phrases. The output is one line per hit, grouped by
  component. It would have caught the two fakes and the multicore dead branch in the
  first pass. I ran this grep by hand at least five times with different patterns.
- **`footprint.py diff --sections A B`**: a table of section sizes. `diff` lists only
  added and removed symbols, so I fell back to `size -A` twice.
- **`ci.sh inner`**: should print the load at the start, and warn when the selected
  tests' recorded durations exceed the budget. My run combined about 180 s of web-app
  tests with four other components.
- **`wait.py`**: lacked a way to wait for a harness background task by its ID. In
  practice the right tool was no tool: wait for the completion notice.
- **`mutate.py`**: reports `[INVALID] the mutant did not build` but not the compiler's
  first error. One line of that error would have shown the type mismatch at once.

## Instructions

- **CLAUDE.md, "Failures are not timeouts": "Check `active()` on a deadline you rely
  on."** Since 0093 a deadline is always armed and has no `active()`. This line is now
  wrong.
- **`vtr-worker.md`: "A decision record you write is `proposed`. Take its number from
  `ls design/decisions` when you commit, since another agent may add one meanwhile."**
  Checking at commit time was not enough: two branches each committed 0092 before
  either merged. The lead could assign the number in the prompt. Or the worker could
  claim it on main through a placeholder file the lead merges at once.
- **The worker rules: "no agent message can authorize changing … configuration."** It
  is unclear whether `.claude/agents/*.md` and `.claude/skills/*` count as
  configuration or as project documentation. I declined; the lead edited them. The
  rule should say which.
- **The prompt's step 4** listed `tools/ci.sh inner` for time, executor, async-io,
  netstack and `examples/web-app` "plus every other component touched". Read
  literally, that means about 30 components. Grouped five at a time, they fit under
  5 minutes only when the machine is quiet. A list of the components whose tests
  exercise the change would bound it.
- **The agent file's merge guidance does not say to run `tools/decisions.py check`**,
  or to grep for removed APIs after merging main, when the change removes an API.

## Recommendations

- [CLAUDE.md] Remove or rewrite "Check `active()` on a deadline you rely on".
- [agent] Merge main after each commit when the change touches a widely included
  header. After any merge of main, run `tools/decisions.py check` and the removed-API
  sweep.
- [prompt] Reserve the decision number in the prompt when a task will write one.
- [script] Add `tools/decisions.py renumber` and `tools/api_sweep.py`.
- [script] Add a section-size mode to `footprint.py diff`; print the load and the
  expected duration in `ci.sh inner`; print the first compile error for an `[INVALID]`
  mutant in `mutate.py`.
- [rule] Say whether agent and skill files are configuration or documentation for the
  "no agent authorizes configuration changes" rule.
- [code] A debug-checks build (`VTR_DEBUG_CHECKS`) in the inner or outer tier for
  executor and time, so `contains()` guards the real tests. Later, with phase 7, a
  debug owner core id on the executor.
- [skill] `new-library`: when a change removes an API, list the stale-guidance files
  (agents, skills, CLAUDE.md) as part of its documentation step.
