# Self-review: Windows from a fresh checkout, and what its failures were

1. **Header.** 2026-12-30. NEWEST 78 to 81 of phase 12r: the whole table on Windows from a
   fresh checkout, `suite_all.py` asking its folder first, and the short batch on what had
   failed. Branch `worktree-agent-ac4e9b02896a42a70`. The first part ended at 323154d4a and
   was merged as 6af0d1129 without conflicts or repairs; the second is not merged yet.

2. **Process.** The order was right: check, contract, trial, then each failure alone. What
   I would do first now is look at what a failed start leaves behind. The trial failed once
   with a 503. The server's log says why, and the suite had deleted it with the databases.
   Everything after that was a search for a second one. It did not come in 36 starts.

3. **Inefficiency.**
   - I removed `build/win` with the trial's folder right after the hand-over, and an hour
     later was asked about exactly that failure. The counts were in the plan, the files
     were gone.
   - `build/fresh` went at the same time, and with it Tokio's and vtr's programs for
     Windows. To build them again took 5 minutes of the next batch.
   - After a commit I ran the row `plaintext` once more on the old code, since the clone
     had not fetched it. `git checkout` had said so, and the line went on after it.

4. **Rework.**
   - The first repair of the ports' clash (error 10048) had no test and I said so. The test
     that the lead asked for reads two numbers from the source and took ten minutes: I
     should have written it with the repair.
   - The repair itself uncovered a second fault: a changed `Beside.cs` made a run on
     Windows end with a traceback. I had tried the new program by hand and not by
     `suite.py`, the way in which everybody meets it.
   - I called the failure "2,000 connections by h2c" in the plan and in my report, by the
     name of the row. It was in the warm-up, which has 64 connections for each way. The
     lead's question about 2,000 beginning at once rests on my words.

5. **The work product.** `suite.py` has 1,283 lines, over the limit of 1,000 that
   `size_check.py` names, and grew by 25 here. `Measured` and `AsMachine` could be a file of
   their own; that is a move for a quiet hour. That a page now names each start that was
   made again is worth more than the search that led to it.

6. **Scripts and tools.** The loop that starts one server again and again, puts the same
   short load on it and prints what all sides said (`build/win/tok503.py`, 60 lines) was
   the third of its kind in this phase. An option of `suite_check.py` would do: `--again
   MINUTES`, one server and one cell, which stops at the first wrong answer with the logs.
   Two wrappers of mine exist only to set the normal priority: `--normal-priority` for
   `suite_check.py` and for `--try` would replace them.

7. **Instructions.** "Remove own scratch when done" has no word on what a failure left. The
   files of an unexplained failure are its evidence and not scratch.

8. **Recommendations.**
   - Rule (`vtr-worker.md`): the output of a failure that the plan calls "not explained" is
     kept until its item is closed, and the item says where it is.
   - Rule (`vtr-worker.md`): a failure is reported with the step and the settings in which
     it came, read from the command, not with the name of the row.
   - Script: the two options of item 6.
   - Code: `suite.py` split at `Measured`, as a move.
