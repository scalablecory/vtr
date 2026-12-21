# Self-review: m1_sim_week inside the minute

1. **Header.** 2026-12-21. Task: bring `m1_sim_week` under the one-minute per-test
   objective (phase 12g item, `plan/upkeep.md` "Slow and load-sensitive tests"). Branch
   `worktree-agent-a1abc612454513021`, merged as c3b13cd8 (fast-forward of 3c3dfae1, deps
   rc=0). Lead notes: none beyond the merge.

2. **Process.** The order worked: locate the test, run a baseline on the three presets,
   profile ASan with `perf record`, then change one constant. Knowing the result, I would
   have run `grep -n sanitized examples/web-app/sim/*` before profiling. That grep shows
   the twin already has a size knob, and the boards' `long_run_*` constants scale with
   it, so the change was clear in two minutes. The profile was still worth running: the
   brief asked whether the run spends time on work the scenario does not need. The
   answer was no, and only a profile shows that.

3. **Inefficiency.**
   - I configured all three presets in this fresh worktree (one background job, a few
     minutes) and built `m1_sim` three times. That was unavoidable for before and after
     times.
   - I ran the two mutants in one chained job, then reran the second after it was
     INVALID (`t1` unused under `-Werror`). Then I ran `--only new` again to prove the
     stored entries, after adding `"preset": "linux-asan"` by hand. In all, three mutate
     runs of about 1 to 2 minutes each where one would do.
   - `tools/ci.sh deps` took 106 s for a docs-and-test-only change.

4. **Rework.**
   - The INVALID mutant: I replaced a variable's only use. `tests.md` warns about this
     ("a mutant that removes a name's only use"), and I missed it.
   - `--append-to` wrote both entries without the `-p linux-asan` preset the run used, so
     I added the preset by hand and reran. `tests.md` warns about this too, but the tool
     could carry the preset itself.
   - I committed the first message through a heredoc, against the `-F FILE` rule.
   - The plan numbers changed from my hand-timed 18.5 s to ctest's 18.2 s. I should have
     timed through `check.py test` from the start.

5. **The work product.** The shape is right: one ternary in the test, beside the existing
   per-board `sanitized` sizes. Two smaller points:
   - The `TEST_CASE` name still says "1,000 clients" while ASan runs 300. Renaming it
     would change no ctest filter ("seven virtual days"), but I left the name alone to
     keep the change minimal.
   - The profile found an `intrusive_list` constructed on each `net::stack::poll`, about
     5% of ASan time in memset. It costs little on optimized builds. It is not worth a
     netstack change now, but it is a lead for M6 (perf).
   - `tools/ci/run.py` still excludes the `long` label on gcc and asan. That label no
     longer marks an over-minute test, so the label itself may be obsolete.

6. **Scripts and tools.**
   - I ran a loop of `check.py test X -p P` over three presets, logging `/proc/loadavg`
     before each, twice. A proposed `check.py test NAME --presets a,b,c --load` could
     print one line per preset with the ctest time and the 1-minute load: that is the
     before/after table every timing item needs.
   - `mutate.py --append-to` with `-p P` should write `"preset": P` into the entry. That
     would have saved the hand edit and the proving rerun.

7. **Instructions.**
   - The brief said to keep what the week proves, "lease renewals, timer wrap,
     counters". The week has no timer wrap: there is no wrap check, and no 32-bit
     counter wraps in 7.5 days. I spent a grep confirming that. A brief should list what
     a test proves from its `CHECK`s, not from memory.
   - "Measure with the test's own output or a quick profile" was good guidance.
   - The upkeep entry's "rather than lowering its workload" read as contrary to
     `tests.md`'s "A long test under ASan runs at a small size". The brief resolved it,
     but the upkeep text conflicted with the rule.

8. **Recommendations.**
   - script: `mutate.py --append-to` records the run's `-p` preset in the entry.
   - script: a per-preset timing mode for `check.py test` that prints load with each
     time.
   - prompt: briefs list a test's proven events from its checks (no "timer wrap" for
     the week).
   - rule: upkeep timing entries say "small size under ASan, full size on gcc/clang", in
     line with `tests.md` "Time", not "rather than lowering its workload".
   - code (M6): `net::stack::poll` constructs an `intrusive_list` each call; check its
     cost in the perf phase.
   - tiers: reconsider the `long` label exclusion for `m1_sim_week` in `tools/ci/run.py`.
