# Self-review: the contract step, the search by rate and P99, normal priority

1. **Header.** 2026-12-30. NEWEST 76 item 1, 77 and the three priority lines of phase 12r.
   Branch `worktree-agent-ac4e9b02896a42a70`, final commit 03cc8fb11, merged as 6584afd52
   and pushed as b489a35f5. The lead resolved `PLAN.md` and `mutations.json`, and repaired
   `suite_contract_test`, which read a load tool that only my worktree had built.

2. **Process.** The table of what a real run does and no trial did came first, and each
   row of it became a short form. That found the largest fault of the batch: five starts
   of each, which our own page advised, can never give a verdict on three servers. The P99
   rule should have begun with the spread that it rests on. I wrote "two starts of the
   same setting differ by about as much" into the docstring and measured afterwards. The
   measurement could not support it: all nine starts were on a busy computer.

3. **Inefficiency.**
   - One commit was refused three times because `plan/phase-12r-benchmark-suite.md` was
     over 40 KB, by 100 to 300 bytes each time. I had not looked at its size before
     adding to it, and the edits between the attempts were guesses at what was enough.
   - The spread took 11 minutes for a number that says nothing. The load average was over
     7 when it began, and I had seen that.
   - The mutants of the batch ran in seven parts, 23 minutes in all, since `suite_test`
     takes 23 seconds and is the oracle of many.

4. **Rework.**
   - `suite_contract_test` leaned on `build/linux-clang-shipped/vtr/load/load` (the lead's
     repair). Its ctest label is `build-nothing`, which says that it needs no built file,
     and nothing holds a test to that. All that I ran, `check.py done` too, ran in the one
     tree that had the file. A run of the test in an export of the commit
     (`git archive HEAD`, a second to make) would have failed at once.
   - The price of a lower P99 said "-40 % fewer requests a second" in the first real run:
     a setting that was slower in step 1 can be taken at the end. The tests with made-up
     rates had no such case.
   - Four mutants survived at first. In each the made-up numbers were too far apart to
     tell two rules from each other.
   - `suite.py` refused one real run, rightly: the merge had made the load tool old. I
     should have built before giving the command.

5. **The work product.** `connections.py` has 440 lines with the search, the rule and the
   page. The rule and its sentences (`taken`, `price_of`, `note_of`, `differed`) are pure
   functions over rates and would be a file of their own at the next change. Not worth a
   commit now. The 3 % stay a chosen number until a quiet run.

6. **Scripts and tools.** A check for tests labelled `build-nothing`: run them in an
   export of the commit without a `build/`, and say which fail there and pass here. For
   the suite's ten it is under two minutes, for a changed one alone seconds. It belongs
   into `check.py done`, for the changed tests of that label only.

7. **Instructions.** "`tools/check.py done` is that end" is true for what the tree has; it
   says nothing of what a fresh checkout lacks. The worker file asks for a fresh checkout
   only for "a tool of several programs" that others will run.

8. **Recommendations.**
   - Script: the check of item 6, in `check.py done`.
   - Rule (`.claude/rules/tests.md`): a new script test runs once in an export of its
     commit before it is reported; a stand-in replaces each path below `build/` that it
     reads.
   - Rule (`vtr-worker.md`): a number that a rule will rest on is measured before the rule
     is written, and not begun while the load average is above the processors that we
     have.
   - Script: `tools/plan.py check` could name the bytes that are over, not rounded KB.
