# The first real system calls, and two tests that hung on the clock

**Header.** 2026-12-31. H66's first open sub-item and H85 (`plan/tools/h-perf.md`), for
12r. Branch `worktree-agent-ac4e9b02896a42a70`. Written before the merge.

**Process.** The small program of known calls came before a server, and paid at once: its
writes cost 3.5 us each while they were watched, which no server's page would have shown
to be wrong. I should have run the page over three servers before I read the first one
closely. Two of the three faults showed only on the second and the third.

**Inefficiency.** One run of three traces refused to start, since my edit of the load
tool's `CMakeLists.txt` had made its program stale. A crowd of busy programs on two
processors failed five tests that need three or four by their own rule: three minutes for
nothing.

**Rework.**

- The shares were parts of the time before the watching. With page faults in the calls'
  place the tests could not show that this is wrong: their times were made up, and were
  small enough.
- Three more kinds of calls changed a number in `test_suite_trace.py`, found because both
  files ran together.

**The work product.** The cost that the page tells is one difference of two loads on a
computer that others use. Pairs by turns (watched, not watched, a second each) would say
more in the same time. It is not worth it before somebody needs the microseconds: the
number of calls does not depend on it.

**Scripts and tools.** A scratch program counted every call that has a number, once for
each server. That showed which kinds were missing from the tool's list.

**Instructions.** None was wrong.

**Recommendations.**

- rule (`.claude/rules/tools.md`): a tool that measures first measures a program whose
  numbers are known, with its own cost beside them, before it measures ours.
- rule (`.claude/rules/tests.md`): a test with a thread that does something every few
  milliseconds counts nothing that the thread does; it asks for each step itself.
