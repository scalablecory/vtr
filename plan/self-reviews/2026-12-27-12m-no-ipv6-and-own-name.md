# Self-review: no IPv6, a finer clock, and the computer's own name

- **Date:** 2026-12-27. **Plan items:** 12m, slice 7 under G (`net::machine_name` on
  Linux) and slice 6's `ask` under F; decision 0261 F and G.
- **Branch:** `worktree-agent-a1011f5d97518fb25`. The second batch (a machine without
  IPv6, the time of day in nanoseconds) is merged as 75a74eb38. The third (two tests that
  failed at load, why `ask` sent nothing, the computer's own name) is written up before
  its merge, as the lead asked for one review of both.
- **The lead's notes:** the second batch had no conflict. The lead's round then stopped at
  two of my tests at a load of 15 to 17, which held a push. The design of the last item
  was approved with three additions (step back also at the takeover, look at the name
  once, `web::found_as`).

## Process

- **"It fails under load" was the messenger of a fault in the product.** I looked for a
  slow wait in `net_linux_beside_avahi_same-later` first, and gave the machine three
  minutes of load, which showed nothing. Then I started avahi at 0.05 s steps after the
  program, on a quiet machine: 15 of 15 runs renamed the computer between 0.6 and 0.8 s.
  Load had only moved the start into that window. A sweep over the start time took a
  minute and should have come first: for any test of two programs, the time between their
  starts is an input.
- **The first test had fixed that time to one value**, at which it works. So the item
  "beside the system's responder" was ticked with a renamed computer in it. A list of who
  starts when (we first, it first, both, it again) was not in the plan of slice 7.
- The design went to the lead as half a page before code, with what avahi and
  systemd-resolved do. That was right: my first thought was to announce the set that
  avahi would, which breaks a MUST of RFC 6762 6.2.
- The other failing test (`net_linux_links_netns`) looked at a state right after it had
  asked the kernel for it. A `REQUIRE` that failed there left its links behind, and the
  cases after it failed for that. A script that holds the kernel's lock of
  links made it fail 2 of 5 times; the ordinary load did not.

## Inefficiency

- I had `ask`'s item uncommitted when the urgent commit was wanted. The check of the
  mutation specs reads the whole working tree, so entries of the unfinished item refused
  the commit of the finished one.
- 60 runs beside avahi were void: `mutate.py` had left the last mutant's program in
  `build/`. It says so among its last lines, and I did not act on it.
- The first sweep over the new code still showed 14 of 18 conflicts. The namespace had
  the machine's real host name, so the program did not know the name for the computer's.
  The number stayed useful as the control.
- The logs of the lead's failed stage had been written over by the next stage, so the
  avahi failure had to be found again without its output.
- `deps` ran by itself and again in the gate (235 s).

## Rework

- The lead's tests: see above. Cause: a look instead of a wait with a bound.
- `begin_host` started as four lines in `run`, which went six lines over the size limit.
  I found it after the mutation entries were written, and three of them went stale with
  the move. `source_lint.py` takes a second, and the worker's brief says to run it at the
  first build.
- Two of the twenty new entries survived, both for one reason: the case had the event
  arrive in the wrong state (a probe after the first answer, two programs whose probes
  never cross because the simulated cable delivers at once). The text of the case said
  "at once"; what ran was one after the other.
- Two entries that I had committed as "not run" survived hours later. One was of the
  urgent repair of the links' test, which had made its cases wait for a state: a quick
  kernel has made the change before anybody looks, so nothing waited, and a program that
  is never told of a carrier passed. The repair of a test needs its mutant before it is
  called a repair. The other was `ask`'s: the case ended with an answer either way.
- My report during the pause named mutation entries by the line numbers of the spec, not
  by their index. `mutate.py --list` prints the index.
- A case for "the name is looked at once" ran `run()` twice, and found an old fault: a
  second run within ten seconds had no name. No earlier case called `run()` twice in a
  row.

## The work product

- `begin_host()` treats a start, a sleep, a link that comes back, a rename and a goodbye
  alike, so the seven seconds are paid again after each. For a sleep and a link that is
  more than needed when avahi is known to be there: then it answers the first question.
  Only a computer without a responder pays, so it can stay.
- The remaining window, as the program takes the name, cannot be closed with RFC 6762's
  MUSTs. Never taking the name while a system's responder is installed would close it,
  but the program cannot know that portably. On Linux the socket's owner on port 5353
  could say it (`/proc/net/udp`); worth a look only if somebody meets the window.
- `wait_for_name` returns a pointer into the link's frame. A reader of the guide found it,
  not I. It should return a copy.
- `net_linux_beside_avahi.py` is now a small lab with four manners. The next one belongs
  in a second file.

## Scripts and tools

- **A sweep over start times** (N-new, `tools/netns/`): two commands, a range, a step, a
  count, and a line of a log that means "conflict"; prints a table of time against
  failures. I wrote it three times (`sweep.py`, `sweep2.py`, `sweep3.py`).
- **A lock on the kernel's links** (N-new): a program that holds rtnl for a given share of
  the time in a namespace of its own, which makes link and address changes slow for
  everybody. 16 of them reproduced in 5 runs what a full machine shows once a day.
- `mutate.py` could leave the unmodified program built, or name the tests whose program is
  a mutant when `check.py` is not used. Its line at the end is easy to lose.
- `commit_checks.py` with paths checks the specs of the whole tree. With `PATH...` given
  it could check the staged content only.

## Instructions

- "Repeats: 5" and the tier limits leave no room for a sweep, and a sweep is what finds a
  fault that depends on time. I took it as a run of its own under five minutes.
- The worker's brief says of a test that fails at load to wait for a state with a generous
  bound. That is right for the test, and hides a fault of the product when it is done
  first. The lead's question "would a program at that load also be wrong?" was the one
  that found it, and belongs beside that rule.

## Recommendations

1. **Rule (`tests.md`):** a test of two programs that find each other sweeps the time
   between their starts, in both orders, before it is fixed to one value; also "again
   after an end".
2. **Rule (`tests.md`):** a test that fails only at load: sweep the times between its
   events on a quiet machine first. Ask of each failure whether a program would be wrong
   too, before a wait is made longer.
3. **Rule (`tests.md`):** a case that says "at the same moment" checks that the two
   events crossed (each side in the state that the title says), not only the end.
4. **Rule (`tests.md`):** a test that waits for a state also asks once that the change is
   told, with the state already reached before it looks. Its mutant (never told) is run
   with the repair, however urgent.
5. **Agent (`vtr-worker.md`):** no unfinished item in the tree when an urgent commit may
   come: commit it with "not run", or keep its entries out of the spec.
6. **Script:** the two under "Scripts and tools".
7. **Code:** `wait_for_name` and `name()` return a copy (open in 12m).
