# sync tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/core/sync/tests/mutations.json`); the
ring mutations use all three shards of `sync_rings_test` as their oracle.

## sync_test

`tests/sync_test.cpp`: a multi-producer channel pipeline with timers run deterministically
under simulation (identical trace hashes for a seed), mutex exclusion across suspensions,
cancellation of event and semaphore waits, channel handoff against a barging sender and a
barging receiver, and queued senders failing on cancel and close. For each primitive: a
grant that is then canceled is kept, and a cancel that is then granted takes nothing; and
the primitive, on the heap, is destroyed after it woke its waiters (granted, canceled and
closed), of which some then run and some are destroyed first. Only linux-asan sees the
reads of a freed primitive, so their mutants name that preset. A mutex destroyed while a
guard holds it panics.

## sync_take_test and sync_dropped

`tests/sync_take_test.cpp` (8 cases): a turn that goes back when its task ends, in the
order of the queue, and when it throws; a stop, before and during the wait; a turn moved,
ended early and put over another; the waiting task destroyed after it was handed one, and
the semaphore; a limit around a task that locks, around a lock alone and around a turn;
and `try_send`'s three answers with a value that can only be moved.
`tests/sync_dropped.cpp` is compiled with `-Werror` five times: `sync_dropped_0` uses each
answer and compiles, in `_1` to `_3` a lock, a turn and a send are dropped, and in `_4` a
channel's values have a move that may throw.

## sync_rings_test

`tests/rings_test.cpp`, run as three shards (`sync_rings_test_1` to `_3`).

- The real ring, wake-flag and bell code under the model checker
  (`vtr/testing/model.hpp`), every schedule with up to 3 preemptions: spsc three values
  into two cells, 1450 schedules; mpsc two producers racing for two cells, 29776; the wake
  flag with two producers and a consumer going to sleep, 85150, and under TSO with one
  producer, 1196. Each checks order, conservation and no lost wakeup.
- The model threads are fibers on one OS thread, so the run is CPU-bound and does not slow
  down with the machine's load: 7 s on linux-gcc and 15 s on linux-asan at load 7.
- Real threads: a million values through an spsc ring and four producers through an mpsc
  ring, in order, none lost. Under TSan (linux-tsan) a relaxed instead of release
  publication is reported as a race.
- The threaded tests also run on linux-aarch64 (qemu-user); that run does not exercise
  AArch64's weaker ordering (the host's order applies).
