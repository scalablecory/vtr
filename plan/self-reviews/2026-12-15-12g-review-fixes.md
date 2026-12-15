# Self-review: the 12g review fixes (ntp, log, text-grid, GOP, throw-trace)

1. **Header.** 2026-12-15. Task: fix the 2026-12-15 adversarial-review findings in library
   code no other worker held: NTPR-1, 2, 4, 6, 8 (ntp part), 9; LOG-4..7; TG-4..7;
   TTL-1, 2. Plan items in `plan/phase-12g-showcase.md` and `plan/phase-13j-exceptions.md`
   (T4). Branch `worktree-agent-a8915ee93b65d3162`, final commit a9471861, merged as
   eea69144. Lead's notes: no conflicts, no fixes; hello_web Linux +1,026 bytes accepted.

2. **Process.** Five components and four reviews in one session ran past one context
   window. I did ntp first and in full (code, tests, spec, mutate), then wrote the log,
   log-linux, text-grid, GOP and throw-trace changes together and built them only after
   all were written. That batch build found five failures at once: a narrowing error in
   a new test (clang only), two older log tests whose expectations the LOG-6 semantics
   changed, and a log-linux test whose pipe arithmetic assumed whole-piece writes. Done
   differently: per component, change, build both presets, run `check.py list --exact`'s
   tests, then the next. The LOG-6 change in particular should have started with a grep
   of the tests for "records on core" (two of them assert the old timing of a drop
   report). I would also have split the brief into two workers (ntp; the rest): the
   findings did not share files.

3. **Inefficiency.**
   - The first ntp mutation run (58 entries, about 25 minutes of wall time on a loaded
     machine) ran with two stale entries and four step-move survivors; finding them
     needed a second run. `mutate.py --check-spec` right after `lint --fix` would have
     shown the stale ones in a second (the formatter changed indentation under my
     `from` text).
   - The NTPR-4 repro from the review counted ordinary pending-to-unfit transitions, so
     my first test failed for a reason unrelated to the fix; one rebuild-and-read cycle.
   - The step mutants survived in the client test because the step there is the
     discipline's first update (no `since_update` yet) and the frequency error is zero.
     I tried a client-level check first (one more cycle) before moving to unit tests of
     the filter and the engine rig, which killed them at once.
   - `footprint.py diff --base main` took under a minute each, cheap enough to run first
     as the brief asks; I ran it after writing TTL-1, which was fine only because the
     design had no alternative to compare.

4. **Rework.**
   - Spec entries made stale by my own rewrites (ntp #39, #44; log seven entries;
     log-linux one; uefi three). Cause: rewriting code an entry quotes; the rule says to
     run `--check-spec` right after, and I ran it late.
   - A mutation (`(void)0;` replacing the only call of `no_runtime`) was INVALID: GCC's
     unused-function warning. Cause: the rule names unused locals and parameters, not a
     static function whose only call the mutant removes; `&& false` was right.
   - `ci.sh deps` refused a tick whose text contained the review's word "untested"
     (docs-check reads it as a status), and the reviews index went stale from my ticks;
     two small reruns.
   - README claimed linux-tsan for the new thread case before any TSan run; caught and
     reverted before commit, and left as an open sub-item.

5. **The work product.**
   - `ntp::pool` now has two structures over the same addresses: the display ring
     (`replaced()`) and the hold table. Kept apart so `ntp_service`'s ring reading did
     not change in an off-limits file; once web-host is open, the ring could be a view
     of the hold table and the duplication go.
   - The refusal hold for the pool's life with a "table all refusals stops adding" rule
     is correct but blunt: with `Held` 8, nine refusing addresses stop the pool. A
     separate, larger refusal set would be better; not worth it before a real pool
     shows nine refusals.
   - The log drop accounting (a 32-bit stamp per record, a 64-bit reported count) is
     simpler than the old pending/saturating counter; the negative-gap clamp is the one
     place only a multicore race reaches, and it is a spec survivor with that reason.
     A TSan or threaded test that makes the race would turn it into a killed entry.
   - `definition_or_abort` exists to make the abort testable; it is a public function
     with one caller. Acceptable; a `detail` name would say that better.
   - The `event_` move on a step has no killing test (open sub-item). The engine rig
     can learn a frequency and then step; that case is about 30 lines.

6. **Scripts and tools.**
   - I ran `git status --short | awk ... | grep -E '\.(cpp|hpp)$' | xargs` three times to
     feed `lint --fix --format-only` and `source_lint.py` the changed files. Proposal:
     `check.py lint --changed [--format-only]` (files changed against main plus the
     worktree), output as today.
   - I wrote one shell loop over six specs (`mutate.py --spec S --since main --quiet`)
     and another over seven gates. Proposal: `mutate.py --since main --spec-of COMP,...`
     and `check.py gate A,B,C` with one summary line per component; the loop works but
     every worker writes it.
   - `mutate.py` reports `[STALE]` only for the run's own spec; after a rewrite I needed
     `--check-spec` over all specs to find stale entries in other components I touched.
     A `--check-spec --changed` mode (specs whose files changed since main) would be the
     right first step after any refactor.
   - `check.py test A,B "filter"` refuses a filter with two tests; I hit it once. Fine as
     is, but the message could say to run them separately.

7. **Instructions.**
   - The brief's scope (14 findings across five components and two hosts) was larger
     than one context; the session was compacted once mid-task. The brief could cap a
     worker at the findings of one or two reviews.
   - `.claude/rules/tests.md`: "never deletes a name's only use or leaves a local set but
     unused" does not mention a function whose only call the mutant removes
     (`-Werror=unused-function` on a static or anonymous-namespace function).
   - The vtr-worker file says to run `footprint.py diff --symbols` "at the first build of
     the change"; for a hosted-only change (TTL-1) the relevant program was obvious, but
     the file does not say which program to pick when the change touches no image.
   - docs-check's refusal of "untested" in a ticked line also catches the word inside a
     quoted finding title; the rule text says not to write `untested` under a tick, which
     I read as the status word, not prose.

8. **Recommendations.**
   - [script] `check.py lint --changed` and `check.py gate A,B,C` with a per-component
     summary.
   - [script] `mutate.py --check-spec --changed`, and run it from `lint --fix` when the
     formatter rewrote a file some spec quotes.
   - [rule] tests.md: a mutant that removes a static function's only call disables the
     condition (`&& false`) instead.
   - [prompt] Brief one worker per one or two review reports; say which existing tests
     assert behaviour a finding changes (here the drop-report timing).
   - [code] Kill the `event_` step mutant with an engine-rig case (learned frequency,
     then a step), and give `log::ring`'s negative-gap clamp a threaded test.
   - [code] When web-host opens, make `ntp::pool`'s `replaced()` ring a view of the hold
     table.
