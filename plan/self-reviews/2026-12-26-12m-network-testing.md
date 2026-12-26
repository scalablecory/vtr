# Self-review: the finished network in a test (0261, slice 3)

- **Date:** 2026-12-26. **Plan item:** 12m, slice 3 of decision 0261: `network-testing`,
  the web server for tests in it, `.local`'s own status, a bounded pipe and a cable in
  `simulation`, and the guides' "Testing your program".
- **Branch:** `worktree-agent-a4b02e683c11f004d`, merged as 9f07d8502.
- **Lead's notes:** only `PLAN.md` conflicted. No fresh reader, since it is test code; the
  lead read the diff. The panic for a stuck program stays, and the executor's missing list
  of frames is in the Linux lead's notes. The checks after the merge still ran when this
  was written.

## Process

- **The half page before the code was worth more than any later step.** The test of
  `trains` as it would read, and a failing one's text, were written first. The lead's six
  conditions came back on that page, and none of them changed code that existed.
- **A test tool needs a test that it finds the fault it is for.** `in_pieces` hands bytes
  over in small pieces, to find programs that take one read for one message. It never cut
  a message under 100 bytes, so it passed the very fault. I saw it only when I planted
  that fault in a program. This should be the first test of anything that finds faults.
- **The guides' programs were written before I read what the release step asks of them.**
  Its first program must be a whole `.cpp`, and tidy refuses lambdas that capture and are
  coroutines. Both came out at the gate, though the second is in CLAUDE.md.

## Inefficiency

- **The closing gate took 22 min 59 s, over the limit of 20.** The cold linux-asan build
  was 6 min 48 s of it. The agent file says to keep that preset built in the background; I
  had read it and did not.
- **The gate ran twice.** I checked for a newer main before the first one, not directly
  before the report, and 33 commits had come by then. The second, on two compilers, took
  10 min 42 s.
- **Two jobs in the background did nothing,** for a wrong option each: `-j` on
  `check.py build`, and `footprint.py diff` without `--symbols`. The second stood at the
  end of a chain, and the chain's exit status was 0. I found it by reading every `rc`
  line. A job of several commands has to end with the worst status, not the last `echo`'s.

## Rework

- **Seven mutants survived the first run,** each a promise in the README that no test
  held: what a closing listener does to those not yet accepted, HEAD and 204 to the byte,
  a datagram to nobody, silence after the last step. Cause: I wrote tests from the code,
  and the README's sentences from the design. Reading the README with "which test says
  so?" finds all seven without a mutant.
- **One mutation entry was withdrawn:** its mutant hangs where it should fail. A guard
  against waiting for ever cannot be proved by taking it away.
- **A certificate of another network was told as refused, not as from nobody,** because
  both authorities had the same name. The seed is in the name now. Cause: the first test
  had one network in it.
- **Host names with a path in them were accepted** (`https://lab.example/path`). That was
  the first careless input that anybody would type, and I tried it late.

## The work product

- **A stuck program ends the whole test program.** The reason is good, the result is not:
  the tests after it do not run. It is open in 12m and needs the executor's list.
- **The step server knows no TLS without the web server,** so `tls-connect`'s
  `lamp_app_test` keeps its own. The two servers should share one way to be secure. Worth
  doing when a second user asks.
- **`dns`' tests still have their scripted server,** as the network has no UDP servers on
  its other machines. That is the larger of the gaps: one fake name server for both.
- **`network` has no guide.** Somebody who starts there is sent to `net-linux`'s.

## Scripts and tools

- **`check.py gate` said "not passed on windows-clang at this code" of two components
  directly after their windows-clang tests had passed in the same call** (`--presets
  linux-asan,windows-clang --only tests`). I did not find why. `gate_record.passed` found
  no valid record. A test in `test_gate_record.py` with that call would show it.
- **`check.py` could run a list of different jobs** and end with a table: each command,
  its status and its time, and the worst status as its own. I wrote that by hand with
  `echo "rc $?"` four times, and it misled me once.
- **`check.py gate` could say at its start that main has moved,** with the number of
  commits. It would have saved me the second gate.

## Instructions

- The brief said "gates once at the end". It should have said **which** end: after the
  last merge of main, directly before the report. The agent file does say it ("directly
  before the closing gate"); I did merge then, but wrote for so long afterwards that it
  no longer held.
- The brief named eight components and all their compilers for one gate under 20 minutes.
  With a cold linux-asan that does not fit. A brief with more than four components should
  name the groups, or say that linux-asan is built first.
- "Move web-client's own hand-made ones onto it where that makes them shorter" was the
  best sentence in the brief: it let me leave two, with a reason.

## Recommendations

1. **tool:** find why the windows note comes after a pass (`tools/gate_checks.py`,
   `tools/gate_record.py`).
2. **tool:** `check.py gate` says at its start how many commits main is ahead.
3. **agent:** a job of several commands ends with the worst status of them.
4. **rule (tests):** a tool that finds faults has a test with the fault planted.
5. **rule (tests):** before the mutations, each promise of the README is read with the
   question which test holds it.
6. **prompt:** more than four components: name the groups of the gate, and the preset that
   is built in the background from the start.
