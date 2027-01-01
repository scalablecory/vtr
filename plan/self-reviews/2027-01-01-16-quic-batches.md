# Self-review: QUIC's several sends and HTTP/3's rounds

1. **Header.** 2027-01-01. Steps 1 and 2 of [QUIC's
   batches](../adhoc/phase-16-quic-batches.md) (decision 0293, step 8), and before them
   the image's 45 lost datagrams. Branch `worktree-agent-a730b7caad52f9d16`, merged as
   b90071a61. The lead: no conflicts, no fixes; the round on linux-clang, four images,
   Windows, size and dependencies passed. A fresh reader had the code before the merge and
   found six things, four of which were repaired.

2. **Process.** The order was right (count, propose, build, reader, repair), and one table
   was missing. Step 2's design had a table of what can happen to *one* connection while a
   datagram is kept back. It had no table of the other connections: who else is ready,
   what waits at the socket, who has sends on their way. Three of the reader's findings
   are cells of that table. I wrote it with the repair; written before the code, the
   driver would have been built once. It even had a wrong row ("a datagram comes from the
   client: it is read after the round"), which was the finding itself in the form of a
   design.

   My own tests had one connection that gathers, or several that all do. None had one that
   gathers beside one that doesn't, though "a lone small answer pays nothing" is the rule
   of this work.

3. **Inefficiency.**
   - The first clang build of a new test file came after its commit, its mutants and the
     merge. An unused constant stopped three sets (linux-clang, linux-asan,
     windows-clang), each of which ran again. The brief asks for both compilers at a test
     file's first build.
   - Old against new took four starts. `probe.py --at REV` refuses a program that includes
     a source of the tree by a relative path, and then a second such include. The loop had
     three passes of a failure that the first one showed.
   - `check.py done` ran twice for a step that could not end (section 6), 7 min 35 s by
     its own count, and the step alone ran after it.

4. **Rework.**
   - The driver's loop was written twice: a count of rounds and a mark in each seat, then
     a second list without either. Cause: section 2. The second form is the shorter one.
   - The test of finding 2 was green on the old code at first. The reader's sequence can't
     happen, since the send loop's last query needs a buffer itself. It needs a second
     user of the pool. Running it on the old code showed that in a minute.
   - One mutant lived: "who gathers has its rounds while datagrams come" was checked over
     the whole run and not between the first datagram and the last.
   - My page estimated 300 to 600 bytes of an image for step 2. Both steps together took
     3,312. The estimate stood beside two repairs of HTTP/3 and not beside a list of the
     new functions; one of those (`connection::holds`) is 863 bytes alone.
   - A sentence said "6,000 seeds found nothing" for a run with other settings than it
     named. It says now which seeds ran.

5. **The work product.** `endpoint` has two lists, the driver asks it three questions, and
   `together.hpp` keeps who is on the way: a reader finds each rule in one place. Two
   things I would look at again. `holds()` walks over all streams after each turn, which a
   count kept at each write would answer in a load; worth it only when a profile names it.
   And the gain of the last repair (1 MiB from some 470 enters to some 155) was a
   surprise: I can say that turns fell from 440 to about 80, and have not isolated why.
   That belongs to the next counts.

6. **Scripts and tools.**
   - **`done`'s step "users compiled"** gives `header_users.py` 45 s (`USERS` in
     `tools/done.py`), for any number of components. This change lies under six of them,
     with 180 sources. A run that is cut is "not finished", and the next run of `done`
     begins it from the first source again, so "give it once more" can't help. Repair:
     `header_users.py` keeps which sources passed with which inputs, as the tests' ledger
     does, and goes on from there; then two runs do together what one doesn't. Until then
     `done` could name the command for the rest, with its time, rather than ask for itself
     again. More seconds alone would take them from the tests.
   - **The two sources that no preset compiles**, `http2_rooms_refused.cpp` and
     `web_server_refused.cpp`, are compile-fail tests: ctest starts the compiler for them,
     so they are in no compile database. They aren't uncovered. Repair: `header_users.py`
     reads the label `compiler-contract:SOURCE`, which both tests have and
     `gate_checks.py` already reads, and prints `check.py test http2_rooms_refused_0,...`
     for them.
   - **A test of the working tree against an older library** was needed ten times ("red on
     the old code"). I wrote `oldrun.sh`: it takes the compile commands of a test, swaps
     the include directories and sources of the named components for those of a revision,
     and links. Proposed: `check.py test NAME --with COMPONENT[,..]@REV`, which prints the
     failed checks.
   - **Old against new for counts:** `probe.py --at REV` could take a quoted include that
     leaves the folder from REV too, or say all such includes in one message.

7. **Instructions.** "Build a changed header template, and a changed test file, on
   linux-gcc and linux-clang both at its first build" was right and I didn't do it. "When
   it says `NOT FINISHED`, give it once more" is wrong for a step that starts anew. The
   brief's "a table of its waits before its code" names who waits and for whom; for a loop
   that serves many it should also say: *and who of the others is ready meanwhile*.

8. **Recommendations.**
   - agent: a design that lets somebody wait has a row for each state of the *others*
     (ready, with input at the socket, with output on its way), and the first test has one
     of each.
   - script: `header_users.py` goes on where the last run was cut.
   - script: `header_users.py` names the test of a source that a compile-fail test
     compiles.
   - script: a test against an older version of named components.
   - agent: an estimate of an image's bytes is a list of the new functions, each beside
     one that exists.
   - code: count held bytes in `quic::connection` instead of walking, if a profile asks
     for it.
