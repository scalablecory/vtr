# Self-review: a quiet connection gives its memory back

2027-01-01, phase 16, `plan/adhoc/phase-16-kept-read.md`; merged as 7e4eb9db3 without a
conflict or a fix of the lead's. Two readers, both before the merge.

## What the next worker should do differently

1. **Measure what the owner would see, before the design.** I counted the bytes that
   callers hold, and the tests were green on that. A reader asked for resident memory:
   over https it was 79.8 KiB for each connection after the pause, where 31.5 had been
   before the batch. Each connection kept a small part in every chunk, so no page came
   back. The program that reads `VmRSS` belongs in the first commit: the repair, cooling
   free runs in the page heap, came late and was a large part of the batch.
2. **A mark is set where the bytes are written**, not where they are sent or read next. My
   high-water marks for the wipe missed bytes in two places that way, and a reader found
   both. First list each line that writes into the buffer, then set the marks.
3. **Before a state is repaired, ask who can bring it about by turns.** The page heap's
   spare chunk was right for one client; two that come and go by turns walked all free
   runs, 194 us under the lock. A table of two actors would have shown it.
4. **Run a new default against the old tests on both compilers on the first day.** The
   quiet time of 1 s made `web_server_memory_test` panic on linux-clang alone. linux-gcc
   was green, so it came to light only in the last hour, like a missing `<algorithm>` that
   windows-clang wants. One set of each there after the first commit costs six minutes.
5. **A mutant that lives: print whether its line was reached.** Two of my tests passed by
   the line: in one the answer had gone before the quiet time, in the other the filter
   named a case that never rests. One `printf` showed it; reading the code had not.
6. **A hazard in a README goes into the release notes in the same edit.** That alone
   failed `done`'s precheck.

## What a tool should do

- **Resident memory for each connection**, as a tool: a server, a number of connections, a
  burst, a pause; it prints resident, taken and held. Mine is a scratch program and a
  Python file (`build/quiet/rest.cpp`, `rest.py`), which HTTP/2's batch needs next.
- `check.py done` names a test that is red on main too as a failure of the branch.
  `web_client_cost_runs` took three commands to clear: it could run a failed test's
  program from main's build and say "main prints the same".
- `gate ... --presets kvm-x86_64 --only tests` passes with four of five components
  skipped. Its last line should count them.
