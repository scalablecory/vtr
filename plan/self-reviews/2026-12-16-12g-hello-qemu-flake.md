# Self-review: hello_web_qemu's kvm-x86_64 flake (12g)

## 1. Header

- Date: 2026-12-16. Task: fix "`hello_web_qemu` on kvm-x86_64 fails about 2 runs in 8"
  (plan/phase-12g-showcase.md). Branch: worktree-agent-a066ca7e86b087c25, last work
  commit 6603c2c0. Merge commit: 5ad87391 on main.
- The lead's merge notes: merged, with the push waiting on its checks. File a tools.md item
  for `mutate.py --append-to` dropping the preset, and assess the silent-skip hazard in
  `host_events`' `requires` checks. Both are filed in this commit (section 8).

## 2. Process

- What worked: reading `hello_qemu_test.py` before the first run, then a 20-run loop with
  nice that kept each failure's log. The baseline failed twice, both on NOW_RTC_LINE. Those
  two logs showed the cause directly: a record logged under the RTC's offset was printed
  with NTP's offset, because the console stamped it at send time.
- What I would change: read the log library's stamping path (console.hpp, paced.hpp,
  text-grid's log_sink) before writing any test. I learned that the display's sink and the
  marked sink each keep their own approximate flag only after the first twin expectation
  failed.
- The mDNS and screendump failure modes came from reading the test, not from a kept log.
  I fixed them on the strength of the code. That is weaker evidence, and the plan says so.

## 3. Inefficiency

- Five or six mutants came back INVALID because a parameter was left unused under
  `-Werror` (`since`, `approximate`, `at`). Each cost a rebuild. Writing the `to` side so
  it still uses the parameter (`(void)x;`) from the start would have saved them.
- `check.py test NAME -p P "filter"` fails: the filter must come before `-p`. That cost one
  run.
- I wrote check.py's keep-failed test twice. Version one ordered by mtime, which ties
  within a second.

## 4. Rework

- Twin case: the 0.5 s line waited through two offset changes, and `line_clock` keeps only
  one change back, so I added `drain_some(1)`. Cause: a wrong assumption about how far the
  drain had run.
- text-grid expectation: a record logged at the same instant as the change counts as
  after it. I moved the record's time instead of changing the rule.
- After `lint --fix` reformatted two lines, two spec entries went stale (hello-web
  `set_utc_offsets(utc, at, ...)`, text-grid `const bool approximate`). `--check-spec`
  found both, but only because I ran it.
- `--append-to` wrote a kvm-x86_64 entry without `"preset"`. I added it by hand (now filed
  as a tools item).
- A check.py mutant survived because the order of the same-second counter was untested.
  The test now covers 6 runs at two per second, so a pruning boundary falls inside a pair.
- The first commit message described a hunk that was not staged, so I amended it.

## 5. The work product

- `line_clock` keeps one change back, and that is enough here: NTP replaces the RTC's
  offset once. A burst of changes during one send would stamp the older lines with the
  wrong offset. A small ring keyed by instant would fix that, but it is not worth doing
  until a source changes the offset more than once a second.
- `marked_log_sink` keeps its approximate and approximate-before flags beside the base
  class's `line_clock<false>`. That state is duplicated. `log_sink` would be cleaner on
  `line_clock<true>`, letting the marked sink read the flag from the clock. That costs a
  byte in the unmarked sink unless the flag stays `[[no_unique_address]]`. Worth doing
  with the next text-grid change, not alone.
- `host_events` reaches sinks through `if constexpr (requires ...)`. A sink with the old
  one-argument setter is skipped without a word. That is the silent-skip hazard, assessed
  in section 8.
- Footprint: x86-64 .text grew 240 bytes and aarch64 .text did not change. That is
  acceptable for a correctness fix.

## 6. Scripts and tools

- My scratch loop (`loop.sh`: run the test N times under nice, copy each failure's log and
  screendump to `run-K/`, print a pass/fail line per run) ran four times, for the baseline,
  the proof and both architectures. Proposal: `check.py test NAME --repeat N [-p P]`, which
  keeps each failed run's log through the new `keep_failed` and prints one line per run and
  a count. It would also take the measurement lock if needed.
- `mutate.py --append-to` drops `-p`'s preset (filed).
- `check.py test` takes its filter only before `-p`. It should accept either order, or
  name the mistake.

## 7. Instructions

- The brief's "keep each failed run's log and screendump" was the step that paid off. The
  kept 4000-character tail would have hidden the cause; the test now writes the whole
  console.
- Agent file: "Pass `--quiet` to a `mutate.py --spec` run whose output you read" holds,
  but it says nothing about INVALID mutants from an unused parameter under `-Werror`. One
  line in `.claude/rules/tests.md` ("Proving a test") would cover it.

## 8. Recommendations

- [script] `check.py test --repeat N`, built on `keep_failed`, for flake reproduction and
  proof.
- [script] `mutate.py --append-to` keeps the preset (filed in plan/tools.md).
- [rule] tests.md: a mutation's `to` keeps every parameter used (`(void)x;`), or
  `-Werror` makes it INVALID.
- [code] The silent-skip hazard. Yes, it should be refused. `set_utc_offset_of` and
  `set_approximate_utc_offset_of` should get an `else static_assert(!requires {
  sink.set_utc_offset(utc); })`. A sink that still has the one-argument form then fails to
  compile, and a sink with no setter at all is still skipped as intended. A concept naming
  both forms would do the same, but it adds a name that only these two helpers use. The
  `static_assert` costs no image code. Filed as a sub-item under the ticked flake item in
  plan/phase-12g-showcase.md.
- [code] `marked_log_sink` on `line_clock<true>` (section 5), with the next text-grid
  change.
