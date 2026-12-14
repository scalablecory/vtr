# Self-review: two network tests that failed under load (13h Q1)

- Date: 2026-12-13
- Task: find and fix why `m1_uefi_e1000e_shipped` (kvm-x86_64) and
  `mq_http_uefi_more_pairs` (qemu-aarch64) each failed once in `ci.sh build-test` at a
  load of about 14, and passed alone.
- Plan item: phase 13h, Q1's sub-item "Two network tests fail under load, independent of
  the QEMU version".
- Branch: `worktree-agent-a6429bdfdb40fdcf7`, final commit 8c87ba69, merged into main as
  a fast-forward.
- Lead's merge notes: no conflicts, no fixes. `test_output_file`, `test_qemu_binary`,
  `docs_check` and `source_lint` passed on main. The lead asked for a sub-item about
  `ci.sh build-test` keeping its logs, which this commit adds.

## Process

The session took 2,690 s and 149 tool calls. Roughly:

- 0 to 6 min: reading both tests, `server.hpp`'s rejection path and the netns helpers;
  configuring and building both presets (136 s and 100 s, under load from the other
  worker).
- 6 to 15 min: the first loops. The e1000e loop failed in run 6 of 10, and its log
  showed `link p` and a stray `u` at offset 0. The cause was plain from that one log:
  QEMU's output file shared its offset with the test's `seek(0)`.
- 15 to 22 min: the fix, a deterministic unit test and its killed mutation, committed.
  That was the useful part of the session, and it was cheap once a failure had been
  captured.
- 22 to 45 min: mq reproduction loops. 123 runs in seven configurations (plain, two at
  once, nice-19 load, QEMU pinned to a busy CPU, 64 fetches at once, a tcpdump capture
  on each, a monitor dump before kill), plus 8 runs of the preset's whole ctest. None
  reproduced "a fetch failed". They did find the AAVMF stall (4 mq runs, 2 tests in one
  preset run).
- 45 to 50 min: diagnostics in `mq_http_test.py`, the plan record, both build-tests,
  the merge and `ci.sh deps`.

What I would do differently:

- **Keep every log from the first loop.** My `loop.sh` ran ctest with
  `--output-on-failure`, so passing runs kept nothing. When the e1000e failure came, I
  had no passing serial log to compare it with. I switched to `-V` by editing the script
  while the loop was running, and the running shell never picked the edit up.
- **Set a stop rule for the mq reproduction before starting.** Roughly 25 of the 50
  minutes went to mq loops: about 30 minutes of wall time, overlapping the e1000e loops,
  and about 40 tool calls. The first 60 runs at the reported load and above gave zero
  "fetch failed" failures. The useful thing they produced, the AAVMF stall, appeared at
  run 13 of the second loop. After that, each new configuration was a guess about the
  mechanism (pinning, then 64 workers) with no failure to guide it. The 64-worker run
  disproved my own hypothesis in three runs. A rule that would have saved about 15
  minutes: stop at about three times the inverse of the reported rate (here 1 in 1 at
  first sight, so even 30 runs is generous) under the reported condition plus one
  harsher one, then record the non-reproduction, add the diagnostics that make the next
  failure explain itself, and move on. Reproduction attempts after that should test a
  hypothesis a log suggests, not search blind.
- **Start the preset-wide ctest loop first, not last.** The lead's failure came from
  ctest -j8 across the preset. Running that condition directly (70 s a run) was the
  obvious reproduction. I reached it only after 100 single-test runs, and it is what
  showed the stall was not specific to the multiqueue test or to MTTCG.

## Inefficiency

- **A guessed mechanism cost about ten minutes of reading.** Before any failure was captured, I
  read the HTTP server's lingering-rejection path, the stack's orphan-reset and slot
  allocation, and the DHCP reboot path, building theories for both tests. None of it
  was the cause: the e1000e cause was in the harness and visible in the first failing
  log. Reading should have waited for a log.
- **Notifications in place of a wait.** I started the kvm-x86_64 build-test with `&`
  instead of `run_in_background`, and needed a separate until-loop job to learn when it
  had finished.
- **Copying logs out of `build/ci-logs/`.** `ci.sh build-test` prints one line and
  overwrites its log on the next run. I copied it to the scratchpad after each run, as a
  separate step. The lead's original failures were lost this way (the new sub-item).

## Rework

- The `-V` edit to `loop.sh` was lost: the running `sh` had already read the loop body.
  The cause was editing a script that was running. Each new loop needed a new script or
  run.
- None of the lead's merge-time fixes: the merge was a fast-forward.

## The work product

- `qemu_run.output_file()` is in the right place: `qemu_run` is what every network test
  driver imports already. Its test reproduces the race without timing (the child writes
  after the reader has done `seek(0)`), so the mutation is killed every run, not by
  chance.
- `m1_test.py` is fixed. `interop_test.py`, `tlsfuzzer_test.py` and `testssl_test.py`
  are not: they are recorded as an unticked sub-item, as the brief's scope asked.
  Converting them is a few lines each and worth doing soon: `interop_test.py`'s
  `seek(0)` at line 260 leaves the offset at 0, so its failure logs can be overwritten
  from the start.
- **A lint for the race?** It is detectable, but not reliably by text: the pattern is a
  file object passed as `stdout=` to `Popen` and later `seek()`ed while the process may
  still run. A crude scan would flag `seek(` in a Python file that passes the same name
  as `stdout=` to `subprocess.Popen`, unless that name came from `output_file()`. That
  finds all four cases in the tree today, and should have no false positives that matter
  (seeking a child's output file when the child has exited is harmless but rare). It is
  worth adding as a `source_lint` check over `*.py` only if more drivers appear; with
  four instances, converting them and documenting `output_file()` in
  `.claude/rules/tests.md`'s shared-helpers list is cheaper. I'd do the latter.
- The mq diagnostic print is small and right, but it is not a fix. The mq item stays
  open with nothing known about its cause. That is the honest state.

## Scripts and tools

- **A loop runner, run several times with variations:** `loop.sh`, `mqloop.sh` and
  `ctestloop.sh`. Proposed: `tools/repro.py TEST -p PRESET -n N [--parallel K] [--load
  nice19:6|pin:CPU] [--keep-all]`. It would run a ctest test (or the preset's whole
  ctest) N times, with every log kept under `build/repro/<test>/<timestamp>/`, the load
  average recorded per run, and a one-line summary per run plus the failure count. It
  would have saved writing three scripts and the lost `-V` edit.
- **A load generator,** `load.sh`: it belongs in the same tool as `--load`, with the
  PIDs it started killed on exit.
- **A capture and monitor wrapper,** `mq_capture.py`: it monkeypatched the test to add
  tcpdump on tap0 and a QEMU monitor socket, and dumped `info status/cpus/registers -a`
  before kill. Proposed: `qemu_run.Guest` takes `VTR_QEMU_DEBUG=DIR` from the
  environment. Every guest then gets a monitor socket, and on a timeout or kill the
  harness writes `info registers -a` and `info qtree` there and keeps the
  socket path in the log. That is what made the stall's nature visible, and it would
  work for every QEMU test without a wrapper. (13h already lists an inspect mode for
  `qemu_run.py`; this is that mode, made automatic on failure.)
- **`ci.sh build-test` misled by omission:** one `[ok]` line, and a log overwritten on
  the next run (now a sub-item).

## Instructions

- The brief's "Reproduce ... keep the log" and "the test bounds its steps" were right.
  It did not say when to stop trying, and the agent file's "If an item proves much
  bigger than expected, finish the rest fully, and leave the remainder as open gaps" is
  about size, not about a failure that does not recur. A line in the `debug-network`
  skill or `.claude/rules/tests.md` would have saved about 15 minutes, for example: "A
  load failure that does not reproduce in about 30 runs under the reported condition and
  one harsher one is recorded, with the diagnostics that make its next occurrence
  explain itself; further runs need a hypothesis from a log."
- The brief's suggestion to use "`nice -n 19` busy loops on 6 cores" barely loads a
  machine: niced loops yield to QEMU. The load that mattered was concurrent QEMU guests
  (ctest -j8). The brief could say: "reproduce under the condition that failed (the
  preset's ctest), first".

### Where a QEMU-stall investigation should start

From what this session saw:

1. The stall ends at the first event on QEMU's main loop (here, a monitor connection).
   Start there: QEMU's main loop missed a wakeup.
2. The stage is always AAVMF's BDS, after the clear-screen and before "BdsDxe:
   loading", where the firmware waits on a timer event (the boot timeout or console
   input) with no device traffic. One vCPU without MTTCG stalls too, so MTTCG is not
   the cause.
3. In QEMU 11.1.4's source (`~/.local/src/qemu-11.1.4`), read how a vCPU thread's
   `timer_mod` of the generic timer (`target/arm/helper.c`, `gt_recalc_timer`) wakes the
   main loop: `util/qemu-timer.c` (`timerlist_rearm`, `qemu_clock_notify`) and
   `util/main-loop.c` / `util/async.c` (`qemu_notify_event`, `aio_notify`,
   `notify_me`).
4. Capture the state *without* waking it: attach gdb to the QEMU process (`gdb -p`,
   `thread apply all bt`) during a stall. That shows where the main loop sleeps and with
   what timeout, which the monitor cannot, since connecting to it ends the stall.
5. Reproduce cheaply: `qemu_run.py --arch aarch64` booting any small image in a loop of
   ctest -j8 load. The stall hit about 3% of boots, so 100 boots give a few stalls.
6. Before the source: check QEMU's issue tracker and the 11.2 changelog for main-loop
   or arm timer wakeup fixes.

## Recommendations

- [skill] `debug-network` (or `tests.md`): a stop rule for reproduction attempts; reproduce
  under the failing condition first (the preset's ctest), not with synthetic load.
- [script] `tools/repro.py`: loops a test or a preset's ctest with every log kept,
  the load recorded and optional load generation.
- [script] `qemu_run.Guest`: on a timeout or kill, a monitor dump (`info registers -a`)
  into a debug directory, opt-in by environment.
- [script] `ci.sh build-test`: keep each run's log (the sub-item added).
- [rule] `tests.md`'s shared helpers: `qemu_run.output_file()` for any child output a
  test reads while the child runs. A lint only if more drivers appear.
- [prompt] For a load failure: say which condition failed (the preset's ctest -j8), so
  the worker reproduces it first.
