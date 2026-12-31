# Self-review: the P99 on Windows that was the load tool's own (two batches)

1. **Header.** 2026-12-30, phase 12r, the lead's messages 160 and 161. Branches
   `tool-stands-still` (`09f4da96d`, merged as `96746170b`) and `tool-stands-still-2`
   (`205f8a6ab`, merged as `9e7343612`). The lead reports the second as right on both
   systems.

2. **What would have shown at once that it was ours.** The message that asks for this
   review speaks of months. It was less than a day: the tool for Windows, with its list of
   all threads, is of 2026-12-29 15:52 (`1055fe5f3`), and the list went on 12-30 at 14:36
   (`84d775f42`). It was wrong from its first hour, and three things would have shown it
   then:
   - **The tool against a server that does nothing.** The Windows tool was tried for right
     answers and right shares, and never for what it adds to a time. One run of 1 s
     against a stand-in, with the tool's own lateness printed, shows 16 ms.
   - **The same load with the tool on two processors.** That was the experiment of message
     160. It took 10 pairs, and its first pairs already told: late in 10 of 10 runs on
     one, in 2 of 10 on two.
   - **One number in every row.** The shares' P99s were 12 to 21 ms on servers that have
     nothing in common, by all five ways. What does not depend on the server is not the
     server's.

   **The tool did say it, and nobody could hear it.** "The tool was late" stood on 23 of
   my 24 runs before the repair and stands on 92 of 97 after it. It lights when the tool's
   part is a tenth of the P50 or of the P99, and at a P50 of 0.3 ms the ordinary 0.07 ms
   are enough. A lamp that is always on is read as a part of the page.

3. **Which check would have stopped the table's P99 from being believed.** None that we
   had: `suite_long.py` keeps the doubt in `NOTED`, "told, and no fault of the server's",
   `suite_check.py` does not count it, and the P99 stands in its cell as any other. The
   check is in the page: a P99 of which the tool's own P99 is more than half is not a
   number, and its cell says "the tool's". **That is still missing, after both batches.**
   I put my new "the tool stood still" into the same list of notes, so it can go unheard
   in the same way.

   It would not be idle now. In 90 runs of 1 s after the repair (vtr, `me`, 12,000 a
   second, a busy PC) the tool's own P99 had a median of 1.0 ms, the whole P99 one of
   1.7 ms, and in 49 of them the tool's was over half. So a P99 below some 2 ms from
   Windows says little about a server, also with the repaired tool.

4. **My own "0 of 10".** After the first repair I reported that 0 of 10 runs were late and
   that the P99 was 1.06 to 2.92 ms. The first half was what I had repaired. The second
   read as "the P99 is well now", and the lead would have told the owner so. In the next
   30 runs 5 had a P99 of 9 to 14 ms. When one run in six is slow, ten runs show none in
   16 of 100 tries: ten could not carry that sentence. I had also left out the first run
   of each series as a warm-up, with a P99 of 20 and 24 ms, and did not say those numbers.
   Then I nearly made the opposite mistake: with 5 of 30 against 0 of 22 I suspected my
   change. Forty runs by turns with both programs showed 2 of 20 and 5 of 20.

5. **Rework.**
   - The first sentence for a standstill compared two maxima that need not be of one
     request, and was silent when all connections were busy. The fresh reader found it. I
     had looked for what the tool already knew, and not asked what a standstill is: the
     loop comes back late. Asked so, it took 11 lines in `worker.hpp`.
   - A refused look at a process, one that ended, and an error in the list of threads each
     gave a wrong share without a word. That is one fault in three places. I had repaired
     the place that the measurement showed and not gone through what each call can answer.
   - The new case of `load_warm_up_test` asked for all that its server can do, passed
     once, and failed as the mutants' oracle. It had not run 12 times before its commit.
   - A loop of 12 runs said "12 of 12 failed" because it read the last line, which was a
     note, and not the exit status. The instructions name just this.

6. **The work product.** `one_run()` drops the share when a process came or went, and only
   a hand-made run has seen that. `server_process_windows.cpp` would take a stand-in for
   its family at little cost. Worth doing with the next change there.

7. **Scripts and tools.** `ab.py` (one load by turns, with P50, P99 and the tool's part in
   a line for each run) and its three copies did all the work of both batches, from my
   scratch folder. It belongs beside the suite: `turns.py`, two or more loads or tools, N
   rounds in mixed order, how many runs of each were slow, and whether that differs.

8. **Instructions.** "A cure is claimed from pairs by turns, not from a series after the
   change" is in `vtr-worker.md`, and message 160 asked for ten runs after the repair. I
   gave what was asked and did not say that ten were too few for the P99.

9. **Recommendations.**
   - Code (`suite_page.py`, `suite_check.py`): no P99 in a cell when the tool's own P99 is
     over half of it, or the tool stood still; the cell says why.
   - Code (`report.cpp`): "the tool was late" judges the P99 by the tool's P99 alone, from
     a half on. The part of the P50 stays in the text.
   - Code (`suite_check.py`): on each system first the tool against a server that does
     nothing. What it shows is the least time that this tool can tell there, and it stands
     on the page.
   - Script: `turns.py`, as in 7.
   - Rule (`vtr-worker.md`): "0 of N" comes with the rate that N runs would have missed
     (about 3/N), and what was left out as a warm-up comes with its numbers.
   - Rule (`.claude/rules/tests.md`): a doubt or warning that stands on most ordinary runs
     is a fault of the warning; count it over the ordinary runs before it is merged.
