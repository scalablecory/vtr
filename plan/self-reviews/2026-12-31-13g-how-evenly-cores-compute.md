# Self-review: how evenly a machine's cores compute, and trials of a machine

1. **Header.** 2026-12-31, `plan/phase-13g-virtual-machines.md` (decision 0292, step 6's
   open findings) and decision 0291. Branch `hv-lanes`, final commit `48ae46a31`, merged
   as `b8bd74e00` (round t329: `load` on windows-clang, seven tests on linux-clang, deps)
   without a conflict or a fix. The two runs on Hyper-V and the timing on a quiet computer
   are still to come.

2. **Process.** What I would do otherwise:
   - **Time the suspect first.** The lock around the shop's rows was my first suspect for
     the dearer request, and I had reported it with a sum of what would fill it (3.4 to
     4.2 us under the lock). A program of 130 lines and 40 seconds said 0.35 to 0.9 us at
     the median for a whole call. It could have been written before the suspicion was, and
     came after the suite's options, which were partly made to test it.
   - **Give the timing its control from the start.** One set of rows for each core beside
     one for all is what made the numbers readable on a busy computer. That was right.
     The placing on other cores came as an afterthought and changed the median by two.
   - The trial of the new options with a real machine in QEMU came after the mutations. It
     found nothing, but a fault there would have cost them again.

3. **Inefficiency.**
   - `load_machine_share_test` failed 5 of 5 while others were building, and I spent some
     ten minutes on showing that the program before my change fails too. At a load of 2 to
     3 it passed at once, 2 of 2. The plan's H80 had the answer.
   - The first form of the range by chance took every count of connections and hung at
     10,000. The second leaves out what is less likely than one in 10^15.
   - Two calls named test targets that do not exist on windows-clang. The preset builds
     only two of `load`'s tests, which its `CMakeLists.txt` says.
   - The timing program failed to link twice (`threads.cpp` was missing, then a library
     by a guessed path), and the script that runs it printed 36 "No such file" lines each
     time, since it does not stop without its program.

4. **Rework.**
   - Four of the six stale mutation entries quote the same line, a list of keys, so each
     new key makes all of them stale. They were edited one by one.
   - A plan line said that Windows' documents promise TCP ports in order. The source is a
     comment of ours. I found that when I looked for the document, before the commit.
   - The phase file went over 40 KB by two lines, and needed `plan.py settle`.

5. **The work product.**
   - `evenly.py` says for each share whether chance explains it, but the judgement over
     several shares is in a scratch script (`host_runs.py`). If such runs are made again,
     it belongs in the suite. Not worth it for one evening.
   - The part of that script that starts the runs has never run. Its verdicts were tried
     on made-up results alone, so its first real call is also its test.
   - The bounds in its verdicts (a third of the gap, two thirds of the factor) are chosen,
     not measured: nobody has yet run the same cell twice to see how far a cost moves.
     Its two 35-row results, the old and the new, will show that first.
   - In 0291 I went past the question and wrote that a hit sets SIEVE's bit only when it
     is clear. That follows from how caches work, and no run of ours has shown it.

6. **Scripts and tools.** `tools/probe.py` is for an experiment on the headers. I built
   the timing program by hand with a list of include directories instead of trying it
   first, and cannot say whether it takes a second form of a header before the tree's own,
   which the image's guard needed.

7. **Instructions.** "While `mutate.py` runs [...] no scratch program on the tree's
   headers is compiled" made me wait about two minutes for mutants of Python files, which
   touch no header. The rule is still right: the exception is not worth its words.

8. **Recommendations.**
   - (prompt) A suspicion with a number that would prove it gets the smallest program that
     measures that number, before tools are built around it.
   - (code) The list of keys that `suite_check.py` clears before a second try becomes a
     named constant, so that a new key makes one entry stale and not five.
   - (script) `load_machine_share_test` says that the computer is busy when its cases run
     out of time, with the load beside it. H80 has the other half, its length.
   - (rule) A measuring script checks that its program exists before its first line.
