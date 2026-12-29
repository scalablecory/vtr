# Self-review: a program on every core of Windows

- **Date:** 2026-12-29. **Task:** phase 12r, batch 7 (decision 0289):
  `net::run_on_every_core` on Windows, and `web::serve` with HTTP/1.1 and https on it.
- **Handed over:** cc101fd77, on 6d824bcdb. The self-review of the Linux half is
  `2026-12-29-12r-every-core.md`.
- **The lead's notes:** merged as 8716f5816 without a repair; linux-clang and tsan passed.
  On windows-clang `iocp_quic_test` failed in 4 of 12 runs, and in 4 of 12 without this
  batch too, so it is not from here.

## Process

The design was right to start with an experiment: whether Windows lets a socket that one
thread accepted go to another thread's completion port. The answer (yes, when no port has
had it yet) gave `unattached_listener` its shape, and it did not change after that.

What I would do in another order: **ask what a run leaves behind on the computer, before
the first repeat.** The tests' clients closed first, and each closed connection keeps its
port for two minutes, of 16,384 that the owner's browser shares. The lead had to tell me
of it, after many runs. The guard that counts the ports at each program's end
came then; it found two benchmarks that nobody suspected (1,000 and 1,999 ports), both
older than this batch. It should have been the first commit.

## Inefficiency

- **A test was called flaky and left.** `iocp_quic_test` failed once in the survey of 94
  tests, 92 refusals of 100. I ran it alone three times, it passed, and the plan got
  "once, not explained". It fails in a third of its runs: three passes in a row happen in
  three of ten tries by chance. The lead spent 36 runs on finding whose it was. Twelve
  runs, of a second each, would have shown the rate at once, and twelve on the commit
  before mine whose it was.
- **`done` ran twice and could pass in neither.** `primes_runs` failed on windows-clang
  from main, for a reason I had read in the survey's log before. `done` has no way to be
  told that a failure is known, so both runs end in FAILED, and the second took 2 min
  45 s of the ten minutes.
- The documents that say "not on Windows yet" were in three places: the README and the
  guide of web-server, and the plan. One grep for the sentence at the start would have
  listed them; the usage check found the second.

## Rework

- **Five of 15 new mutation entries were no good at the first run:** two survived, three
  gave no verdict. The causes were one: a test that waits for what the mutant never does.
  A socket that is not attached was "closed", by the client's own limit of two seconds; a
  keeper that is not woken hung the program. Every wait in a test of threads needs a bound
  of its own, and the check must be of what happened, not that it ended.
- **The queue that is full never was.** 1,000 clients did not fill it since the accepting
  thread kept up. A door at which nobody accepts and 300 clients do.
- **The accepting thread's pause was 15.6 ms, not 1 ms.** The code asked for a wait of a
  millisecond, and Windows rounds that to its tick. The reader measured it (200 waits took
  3,115 ms), not I. A duration that is written in code is measured once on each system, at
  its first build.
- A warning of clang-tidy for Windows alone came at the hand-over, in a header that Linux
  had accepted.

## The work product

- `system_cores.hpp` of net-windows and of net-linux say the same to `detail::doors` in
  two ways, and a third system will copy one of them. The list of what a system owes is in
  a comment; a concept would have the compiler say it. Worth doing when the third comes.
- The accepting thread calls Windows four times for each connection. Two are to undo what
  the socket has of its listener. `AcceptEx` on the core's own port would need none of
  them, but then Windows deals the connections out, not we. It waits for the measurement.
- `iocp_loopback_only.cpp` now also counts ports; its name no longer says what it does.

## Scripts and tools

- `win14.sh` in my scratch files: N starts of a test on windows-clang, each with its time,
  the ports in TIME_WAIT before it, and what failed. `check.py test --repeat` does not
  wait for ports and ends at the first failure. With "N runs, k failed, with these values"
  as its last line it would have answered the lead's question of `iocp_quic_test` in one
  command.
- `check.py test` prints the failed check, but a count of what failed over several runs
  has to be made by hand.

## Instructions

- `vtr-worker.md`, on Windows programs: "Clients in tests and probes end with a reset
  (`SO_LINGER` on, 0 s) or keep their connection". It is checked now by the guard, and can
  say so.
- "Repeats: 5." is for a test that passes. For one that has failed nothing says how many
  runs show that it is flaky. Five miss a rate of one in three in 13 of 100 tries, three
  in 30 of 100.

## Recommendations

1. **agent:** a test that failed once is run 12 times, on the commit before the change
   too, before the plan says "once". The line gives the rate, not one run.
2. **script:** `check.py test --repeat N` with a way to go on after a failure, which ends
   with the count of failures and the values that the failed checks printed. On
   windows-clang it waits for the ports.
3. **script:** `done` takes a failure that is on main as known when the plan names it, and
   says so in its last line.
4. **agent:** a wait or a pause that code asks for is measured on each system at its first
   build.
5. **agent:** a test of threads bounds every wait, so that a mutant is a failed check and
   not a run without a verdict.
6. **code:** a concept for what a system gives `detail::doors`, with the third system.
