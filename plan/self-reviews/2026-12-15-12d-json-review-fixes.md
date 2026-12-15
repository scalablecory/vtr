# Self-review: json review fixes JSR-1 to JSR-7 (2026-12-15)

- Task: fix the json adversarial review's findings, JSR-1 to JSR-7
  (`plan/reviews/2026-12-15-json.md`), under 12d's json item.
- Branch: `worktree-agent-a231c7318c95b4d30`. Merge: `3a455e17`.
- Lead's merge notes: no conflicts and no fixes. The `std::int8_t`/`std::uint8_t`
  deviation from the brief (they stay integers) was accepted.

## Process

The order that worked: apply the patch's cases by Edit, fix JSR-2, JSR-3 and JSR-6
together, build and test on gcc (2.7 s build), commit. Then the speed work, then the
specs, then plan ticks and the README.

What I would change:
- **Measure once, at the end.** I started a locked baseline measurement before changing
  any code. It sat waiting for load under 1.0 for about 10 minutes while other workers
  built, and I killed it. A base binary copied aside, plus one locked run at the end,
  would have done.
- **Ask about the lock ceiling up front.** The final measurement waited about 40 minutes
  even with `--max-load 2.0`. I should have asked the lead for the ceiling at the start
  instead of discovering that the machine never gets under 1.
- **Read the full path before picking a fix for JSR-1.** I first did the cheap 2x (60-bit
  passes), measured it unlocked, and only then designed the 60-digit first attempt. Had I
  read `decimal.cpp`'s right-shift remainder loop first, I would have seen up front that
  it runs `k` extra iterations every pass.
- **Run ASan before the first commit of new arithmetic.** The negative-index read in
  `near_half` (a significand under 1 after the subnormal shift) showed up only because I
  wrote a test for long texts around the least subnormal and ran it under ASan. I found it
  by reading the code, after the first commit of the speed work. The tests then passed on
  clang without catching it; only ASan did.

## Inefficiency

- **Waiting on the lock:** about 55 minutes, in two locked runs that waited
  (`collect.py`, then `lock.py run` for the sweep), and about 25 `wait.py` calls of 95 to
  99 s each, every one printing nothing new. This is the main cost of the session.
- **A wasted A/B:** `collect.py json0_bench json_bench` merged the two binaries' rows,
  because the benchmark names are the same. The "before" column was lost, so the README
  cites the review's numbers for it.
- **Merges of main:** `PLAN.md` conflicted both times. The `no_conflict_markers` hook
  refused a compound `checkout --theirs && plan.py write && git add && commit`, because
  it inspects the file before the command runs. Two extra tool calls each time.
- **Gate rerun:** the first gate failed in 7 s on a stale `plan/reviews/README.md`.
  Ticking review ids changes the index, and I had not run `indexes.py write reviews`.
  Its cost was small, but `ci.sh deps` run before the gate, as the agent file says,
  would have caught it.

## Rework

- **The exact-half branch of `near_half`:** I wrote it, then `mutate.py` reported it
  `[SURVIVED]`. It was redundant: `should_round_up` already rounds an exact half up when
  `truncated` is set. Removed with its entry. Cause: I did not trace how the rounding
  code uses `truncated` before writing the check.
- **Out-of-bounds read:** `digit(at)` read `dec.digits[negative]` when dp < 0, and I
  fixed it. Cause: I assumed the scaled significand is always at least 1, which is false
  for subnormals rounding to 0 or 1.
- **Stale spec entries:** the right-shift and the `to_bits` returns changed under two of
  the review's entries, and `lint --format-only` flagged them as STALE. I rewrote their
  `from` text.
- **Claims in comments:** the first comment said the first attempt "costs a thirteenth"
  (not measured) and that texts "past its 38th digit" fall back (wrong: about 54 digits).
  I corrected both after the sweep's timings disagreed.

## The work product

- **The two-attempt design:** it keeps decision 0109's no-tables choice and stays inside
  `to_double.cpp`. The decimal gained one `int limit`. The coming charconv move stays
  mechanical.
- **Untested margin:** the error bound behind `half_window = 38` is argued in a comment,
  but no test fails if the margin is too small. A test that forces maximal truncation
  error would be worth having when charconv lands.
- **Short texts are still the worst case:** the cost is the left-shift carry chain over
  about 80 digits, at about 3 ns a digit. Limbs in base 10^9 would cut it by several
  times. The open faster-path item covers this; it is not worth doing now.
- **`token::none`:** cleaner than a separate "started" flag, and no caller outside the
  component exists yet. A switch over `token` in 12g's binding must handle it.
- **The skip fuzz check:** it computes the end of the skipped value from the full read's
  items. It is correct for valid and failing texts, but the matching logic is
  hand-written; a short unit test of `check_skip` itself would make it reviewable.

## Scripts and tools

- **`collect.py` merges same-named benchmarks across binaries:** it keys `best` by
  benchmark name only, so an A/B of a saved base binary against a new build prints one
  merged table. It should key by binary and name, or have an `--ab BASE NEW` mode that
  prints both columns and the ratio.
- **No long wait for the lock:** `wait.py` stops at 100 s a call, so waiting 40 minutes
  for a locked run cost about 25 calls. It needs a mode that waits until a background
  job's lock run ends, without spending a call per 100 s on a run that is only queued.
  Or `lock.py status` could print the expected wait: the load trend and how long the
  load has been over the ceiling.
- **A worst-case sweep for number parsers:** a `tools/perf/` script that times
  `to_double` over a generated grid of texts and prints the worst per byte and per
  number, under the lock. I wrote it as a scratch probe (`sweep.cpp`). With charconv
  coming, it belongs beside that library's benchmark as a bench case.

## Instructions

- **The measure skill:** "It waits for the 1-minute load below `--max-load` (default
  1.0)". On this machine, with two build agents and an editor's language server, the
  load never got under 1 for an hour. The skill should say what to do then (the ceiling
  to use, and how to record it), so a worker does not discover it by waiting.
- **The brief's new test rule:** it asked for a new rule in `.claude/rules/tests.md`,
  but the rule was already on main. I extended it rather than adding a second one. The
  brief could say "extend" when the rule already exists.
- **The brief on JSR-2:** "add deleted overloads for char types (char, signed/unsigned
  char, ...)" would have refused `std::uint8_t`. A brief that names a fix should also
  name the types it reaches through typedefs.

## Recommendations

- **script:** `collect.py` keys results by binary and benchmark name, and gains an A/B
  mode with both columns and the ratio.
- **script:** `wait.py`, or `lock.py`, gets a long wait on a queued lock run, so one call
  covers it.
- **skill:** `measure` states the load ceiling to use when the machine never gets under
  1, and how to record it.
- **agent:** before the first gate, after ticking review ids, run `tools/indexes.py write
  reviews`, or run `ci.sh deps` first as the agent file already says.
- **code:** charconv adds a test that pins `half_window`'s margin, and a unit test of
  the read fuzzer's skip checker.
- **prompt:** a brief that names types to delete checks which typedefs alias them.
