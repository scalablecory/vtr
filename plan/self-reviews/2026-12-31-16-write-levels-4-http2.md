# Self-review: step 4 of the write levels in HTTP/2

- **Date:** 2026-12-31. **Plan item:** phase 16, decision 0293's step 4, HTTP/2's part.
- **Branch:** `worktree-agent-a730b7caad52f9d16`; commits a3b333f63, f74f093fb, bb68570ce,
  c2df35664, d2c93db1f, 3d4b78bca, 0378f65da, a543ed15a, 26ee5c41f and two merges of main.
- **Merge:** fdef73651 (round t345). The lead had no conflicts and made no fixes.

## Process

Two readers looked at the code, and both found faults that a test of mine should have
found first.

| Finding | The test that was missing | Why I had none |
|---|---|---|
| After a stop a last word with `io::write` or `io::flush` reset its own stream | The page `/last-word` at each level | It used `io::more` alone. The random test took the reset for right: its rule said that a handler that was told may be cut |
| A client that opens no window holds an ending server | A shut window, PINGs and a stop, with the default settings | Every test set its own time-outs (100 s in the random one), so the default of zero was never run |
| The last of many writers fails though the client reads | The text twin of the rooms' case | The rooms had the case. I did not ask which cases of theirs text needs too |
| 21 segments where 8 do | A count with handlers that are ready again at once | I had the count (`busy_8_more`) and reported it as a result, not as a fault |
| A slice with a level waited for the rounds | The busy test with the level on the slice | It called `out.flush()` only. A level can be given in three places: text, slice, flush |
| A flush during the connection's own write was forgotten | A layer whose write waits, with a second busy stream | `holding_stream` completed each write at once |
| A refused request's page had no time limit after the stop | A refusal page beside a stop | No case had the two together |

Three causes cover all seven. A level, a stop or a wait was tried in one of the places
where it can come, and not in each. A stand-in never waited and never failed. And a random
test's rule was copied from what the code did. A table of "who writes" (text, slice,
flush, end, refusal page) against "what happens meanwhile" (a stop, a write under way, a
shut window, a reset, others ready) has a cell for each of them. I had the table of states
for the design and did not go through it again for the tests.

## Four faults that main had too

The dates come from reading the code at the commits named. I did not run a test there.

| Fault | There since | Days | Why nobody saw it |
|---|---|---|---|
| A stream that waits for its next event kept an empty response buffer | 51dae324e, 2026-12-15 | 16 | No test had more idle event streams than buffers. A new case with 100 found it |
| A stream that was reset kept its text buffer until its slot was free | 51dae324e, 2026-12-15 | 16 | `http2_streaming_test` and `http2_ending_test` don't look at the pool at all; `http2_rooms_ends_test` does when all is over |
| GOAWAY waited for the output to be empty, which a handler that always writes prevents | 51dae324e, 2026-12-15: the order is that of the first server of 2026-12-11, and streaming handlers made it a fault | 16 | `http2_ending_test` asked whether the connection ended, not when GOAWAY went |
| The page of a refused streamed request had no end | 4168dc5da, 2026-12-29 | 2 | That commit's test, `http2_refusal_test`, has plain handlers alone, none that streams |

The first two are the same omission: a pool is counted at the end of a test, if at all,
and not while the streams wait. `tests.md` asks for a resource with its pool exhausted; it
does not ask for the count while everything is idle.

## Inefficiency

- `done` took 8 min 10 s and was red for one mutation entry (below). With the repair and
  the gate after it the feature went over its ten minutes.
- I knew before `done` which entries had not run and named them. `done` was then the first
  to run them, which is the dearest place for it: one of the nine was red.
- The whole set of http2 ran again on two compilers after each of the two readings.

## Rework

- **Entry #406.** bb68570ce changed `post()` and made `stop_handlers()` mark every
  response as failed. The entry's quote was gone, so I gave it the nearest new line and
  kept its test and its reason. The mark now did the work in that test, so the mutant
  lived. The line is still needed in one case, a handler that throws after its connection
  broke, and that case had no test. `tests.md` has the rule ("a second guard ... reruns
  the old guard's entries"). I wrote "not run" in the message and let it lie through four
  commits.
- Another old entry (289) had lost its meaning in the same way; it was found when it ran.
- d2c93db1f's message counted two new cases as six and was amended. The number came from
  memory.
- A new case declared its arena after the fixture that uses it. linux-asan found it; gcc
  and clang passed.
- The first version of the refusal page's case waited longer than `linger`, so its reset
  was lost. It tested the close and not the page.

## The work product

- `server_connection` has a mark for each thing that may be left to do (`left_`, `told_`,
  `owes_`, `gathers`, `hurry`), and the faults of both readings lay between two of them.
  Before another is added, they belong in one small type with a test of its own that needs
  no connection.
- The stop's time belongs to the connection, so one late head prolongs all its streams.
  The next item looks at a time for each stream.
- `server.hpp` stands at its limit of 1,000 lines, so the next member needs a split first.

## Scripts and tools

- `mutate.py --check-spec` accepts an entry whose quote was changed by hand, and says
  nothing of its verdict. It could print "its quote changed since its last verdict: run
  it" for the entries of a commit; `--unproven` knows this, but only who asks is told.
- `build/step3/end9.sh` is the third list of this kind in three batches (precheck, 32-bit,
  windows-clang, asan, users, QEMU, footprint, counts). The wish of the last review
  stands: `check.py done --plan` names parts that a mode could run while one develops.

## Instructions

- `vtr-worker.md`: "An entry that did not run is named ... and the commit after its run
  names it again with the verdict." It sets no time for the run. An entry whose quote was
  changed because the code around it changed should run before the next commit: seconds
  each, and it is the one with the greatest chance to live.

## Recommendations

- **Rule** (`tests.md`): a pool is counted while every stream or connection waits, not
  only at the end.
- **Rule** (`tests.md`): a feature with a choice (a level) is tried at each call that
  takes it, and the list of these calls stands beside the test.
- **Rule** (`tests.md`): what a random test forgives is written before the code runs, and
  each clause is asked whether the program's user would forgive it too.
- **Agent** (`vtr-worker.md`): a mutation entry that got a new quote runs before the next
  commit.
- **Script** (`mutate.py --check-spec`): warn of an entry whose quote is newer than its
  verdict.
