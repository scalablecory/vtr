# Tools: H. Perf, bench and the lock

## H. Perf, bench and the lock

*8 done: [in full](../done/tools.md).*

- [ ] **H86.** Memory for each connection: a server, a number of connections, a burst, a
  pause; prints resident, taken and held for each. Needed by HTTP/2's memory batch
  (phase 16); a scratch version is in the quiet-connection worker's worktree,
  `rest.cpp` and `rest.py`. (Quiet connection self-review, 2027-01-01.)
- [ ] **H66.** `suite_trace.py` divides the kernel's line (by system call, or by what the
  kernel names without rights): it was 60 to 86 % of the time in the first traces. Before
  the first optimization that rests on a trace. (12r TechEmpower self-review, 2026-12-29.)
  - [x] What the system counts by itself, for a request (`tools/perf/kernel_side.py`,
    `test_perf_calls.py`): the processor time in the kernel, sleeps, forced switches, page
    faults and io_uring's operations on Linux; reads, writes, other calls for a device and
    page faults on Windows. Tried for some seconds on all three servers on Linux, with the
    page's line for each; on Windows only on a small program.
  - [x] On Linux, by system call: how often for a request, how long each computes and
    waits, what is in no call, and what the watching cost (`tools/perf/calls.py`). At most
    64 events are open at once. The kernel keeps the events' numbers for who may read
    `/sys/kernel/tracing`; nobody guesses them, and without them the page says how to get
    them (`plan/briefs/linux-baseline.md` has the command).
  - [x] Real system calls were watched in WSL, with the numbers that the owner allowed to
    be read once (2026-12-31): first a small program whose calls are known, then each
    server on Linux for some seconds at 3,000 requests a second and a load of 5 to 13 (a
    trial of the tool, no result). The parts stay below the kernel's line, with 9 to 42 %
    of the processor time in no call. .NET needs 4 threads of the 16 and, for 64 events
    at once, 5 rounds; the others 1 thread and 2 rounds. Repaired: each record made an
    interrupt (a write of 3.5 us for the small program, 0.5 since); the calls' times,
    which have the watching in them, were parts of a time without it, and came to more
    than the kernel's; the page says by how much a second differs by itself; `ioctl`,
    `membarrier` and `getrandom` were not counted.
  - [ ] What the watching costs a server is known coarsely: 17 to 59 % of its processor
    time while times are taken, where one second differed from another by 11 to 31 %. That
    is more for each call than in the small program, and why was not looked into. So "us
    for each" is an upper limit, and the number of calls is what to go by.
  - [x] vtr's ring is divided by operation, and its system calls by their reason:
    `suite_trace.py --count-operations` takes `shop_counted`, whose `ring.cpp` is built to
    count (`uring_counts_test`, `test_ring_counts.py`). Tried three times for some
    seconds; what it showed is in `plan/adhoc/phase-16-enters.md`.
  - [ ] On Windows the kernel's line is not divided. What would do it is Windows' own
    kernel tracing with samples, which names the functions of `tcpip.sys`, `afd.sys` and
    the kernel inside a call. It needs a runner that the owner installs once, as
    `tools/perf/counters/runner.ps1`: it would record samples of the whole computer for
    some seconds and give out the lines of the one program asked for. And it needs
    Microsoft's symbols of these files, downloaded from its symbol server. The lead asks
    the owner when the analysis is there.
- [ ] **H67.** `conformance.py --cores 1,4` asks one server after another, and the race
  finder of `/cached-queries` (`race.py`, a scratch script) stands in the suite. (12r shop
  everywhere self-review, 2026-12-29.)
- [ ] **H68.** `suite_check.py --hyperv` first runs `hyperv_cached_ram_demo` with the
  table's memory, and prints the uncached pages and the slowest load. (12r many
  connections self-review, 2026-12-30.)
- [ ] **H69.** The image's profile (samples by part, the time of a load in 8 and 512 MiB;
  branch `many-profile`) as an option of the shop's image, printed at its end alone. It
  found the uncached RAM. (The same.)
- [ ] **H70.** `suite_check.py --ready`: which programs are out of date, without a run; and
  `suite_all.py` builds Windows' too. (12r suite for others self-review, 2026-12-30.)
- [ ] **H71.** `conformance.py --until-it-fails N --capture` repeats a case after those
  before it and keeps the capture of the failed call: it stands for five scratch scripts.
  (12r databases' machine self-review, 2026-12-30.)
- [ ] **H72.** `sources()` of `benchmarks/suite/built.py` takes the arguments of a server's
  build and not the text of `servers/build.py`: today a changed comment there makes every
  program stale and the readings in `judged.json` void. When the servers are built again
  anyway. (12r suite-long self-review, 2026-12-30.)
- [ ] **H73.** `suite_contract.py` takes programs from elsewhere and a number of times, for
  a fault that comes once in ten. (12r round-trips self-review, 2026-12-30.)
- [x] **H74.** `suite_check.py --again MINUTES`: one server and one cell again and again,
  up to the first try that does not go right, with what all sides said (`again.py`); and
  `--normal-priority`, for `suite.py --try` too, for one server on Windows. (12r
  windows-table self-review, 2026-12-30.)
- [ ] **H75.** `fresh_ubuntu.py COMMIT`: the page's command from its beginning in a fresh
  Ubuntu machine, given at each commit that is to be called ready (today a script in one
  worktree). And each step of `suite_all.py` that keeps finished starts is tried with a
  start that breaks its page: the same command must go on. (12r page-in-a-fresh-machine
  self-review, 2026-12-30.)
- [x] **H76.** `suite_check.py` calls a share `open` whose own movement explains a miss,
  or makes a hit luck, with the command that asks that cell again in another folder, and
  `suite_all.py` goes on, up to 5 of the 45 shares (`share_cell.py`, `share_cell_test`).
  Before it a sound table ended with 1: at 2266ec166 on Linux 575 of 576 (vtr, h3, 75 %
  asked, 82.4 % measured), then 6 of 6 right. All tries stay on the page. (The lead,
  2026-12-30.)
  - [ ] The 5 is a reckoning from 4 in 100. By the new words the two whole tables for
    Linux of 2026-12-30 have 2 and 3 open shares; more tables would show whether it is
    right.
- [ ] **H77.** `suite_check.py FOLDER --read`: the words and the page of a folder that
  exists, without a run, to try a changed rule on the tables there are. (12r four-words
  self-review, 2026-12-30.)
- [ ] **H78.** A row of `suite_check.py`, run only when asked for by name, that holds one
  rate for 20 short runs and prints the cost of a request in each: it tells a server whose
  work moves from a search for the rate that does. (The same.)
- [x] **H79.** `suite_check.py --list` says how many cells a run with these options will
  ask, and how many cannot be asked; it needs no folder. And half of
  `test_a_part_gives_the_tool_the_processors_of_databases_that_are_elsewhere` tried
  `--hyperv` without databases elsewhere, which can't happen any more: it has `--machine`
  there. (12r one-way-to-databases self-review, 2026-12-30.)
- [x] **H80.** `load_machine_share_test` takes 9 s, and `load_server_cpu_test` 20 s on a
  quiet computer (44 and 52 s before). The one Python process was not what made the
  machines slow: alone "waits" took 19.7 s and beside all others 20.0, "waits at first"
  23.7 and 23.8. The looks of the search itself took the time, so these cases moved to
  `load_shares_test`, which plays every look and needs no server. Beside two builds of the
  whole tree, at a load of 8 to 15, each ran 12 times without a failure, in 9.5 and 25.5 s
  (medians). What fails while other programs have the processors is a `[SKIP]` with the
  load; before, five of eight cases were skipped in silence at a load of 11.
  (`running_test`; 12r what-stops-a-machine, tool-threads and 13g how-evenly-cores-compute
  self-reviews, 2026-12-31.)
  - [ ] At such a load `load_server_cpu_test` judges little: four of its five cases were
    skipped in the last of the 12 runs. A server that computes for a set time of its own
    processor is needed for these, so only a quiet computer gives their verdict.
- [x] **H81.** `load`'s result file has how busy the tool's threads were and the rate it
  got to, for a share that was not reached because of them (`tool_was_busy`), and
  `share_cell.name_the_tool()` reads these. It read the printed sentences before, and a
  changed word in `load/shares.cpp` made a fault of a result. A file of an older `load`
  lacks the field, so its share stays a fault, as one that nobody explained. The page
  calls the tool the limit only from 90 % of one thread on. (12r tool-threads self-review,
  2026-12-31; the 90 % is the lead's.)
- [ ] **H2.** `insn.py --target NAME -p PRESET`: builds the target, a GCC `-O2` binary
  where the preset is Debug, finds its binary. (From the io-prototype step 4 second
  self-review, 2026-12-16; also tools batch 5, 2026-12-15: linux-gcc is Debug, so the
  routing work built GCC's by hand.)
- [ ] **H3.** `insn.py` tables: several benchmarks in one table, `--pair A B` printing two
  cases side by side under their names, `--each --minus BASE --per N` for a probe's
  per-variant table without hand arithmetic, and tools/perf/variants.py, instructions per
  case for each compile-time variant of a benchmark. (From tools batch 5, 2026-12-15;
  also one-arena design and io-prototype step 4 second, 2026-12-16; `default_pool`
  give-back, 2026-12-17.)
- [ ] **H4.** `insn.py --by-function --base OTHER` (or `--diff OTHER`): a per-function
  change between two binaries (`--base` prints only the new list). (From tools batch 5,
  2026-12-15; also 12g (i3) lists and bitmaps, 2026-12-16.)
- [ ] **H5.** An instruction-count ratchet per benchmark, as the footprint gates ratchet
  bytes (WRP-3's inlining has no other guard). (From tools batch 5, 2026-12-15.)
- [ ] **H6.** `insn.py` names a harness without `--iterations` instead of printing
  valgrind's log, and names the valid iteration multiple when it refuses a count. (From
  tools batch 5, 2026-12-15.)
- [ ] **H7.** `lock.py run -- tools/bench/collect.py` waits on itself (collect.py takes
  the lock its parent holds) until the wait runs out: a tool that takes the lock inside
  `lock.py run` is told so at once, or is admitted as its holder's child. (From the QPACK
  batch, 2026-12-22; met again by usage-linux, 2026-12-24.)
- [ ] **H8.** Lock and collect limits labelled as maximum admission load, with admission,
  sampled range and release load apart; median-of-process-medians apart from collect's
  fastest median; idle exit work out of counters; bounded parameter selections and
  expected fixture, comparator and count metadata in insn and collect retention, with
  pointwise deltas, independent maxima and ties; interleaved and reversed wall sweeps,
  failure and finally records kept beside exact counts and idle phases. Admission does not
  establish a continuous bound or a speed claim. (From the counted-parts self-review,
  2026-12-20: admitted below 1.0, sampled 1.18; also adjacent receive, 2026-12-20:
  admission 0.30, range 0.295–0.713, end 0.737, 44.935 s; parser experiments,
  2026-12-20: a 459-cut batch with 1850 rows and 9258 terminal processes, admission 0.83,
  samples 0.827–1.783, release 1.135; TAP/holes, 2026-12-20: HTTP admission 0.94 later
  sampled 1.93457.)
- [ ] **H9.** `tools/perf/lock.py` refuses, or gives an estimate, when the load stays high
  (it refuses with exit 75 after `--wait` seconds today), and the `measure` skill sets a
  cut-off after which a measurement is a recorded gap. (From the http frames
  self-review, 2026-12-13: 15 minutes lost at a load of 9 to 17.)
- [ ] **H10.** A per-item mode in `bench.hpp`, so `insn.py` counts a single request of a
  benchmark's set. (From tools batch 5, 2026-12-15.)
- [ ] **H11.** `gheap_compare` takes `--builds A,B,C --rounds N` (rotated order, medians
  and spread, raw lines kept, exit 1 when a side or round is missing). (From the Windows
  PC's StorVSC, heap round 2 and over-aligned frames notes, 2026-12-22.)
- [ ] **H12.** A short listing of a benchmark's measured loops. (From the Windows PC's 13g
  and 13i self-reviews, 2026-12-22.)
- [ ] **H13.** An inline_count.py in tools/perf: the instructions in one function's body
  as compiled, for fast-path claims (with D9 for choosing the image). (From the 12g arena
  self-review, 2026-12-16.)
- [ ] **H15.** A new tools/perf/exits.py: VM exits a request, from the idle-timer batch's
  `count.py`; and `insn.py` over a benchmark's `--filter` for two binaries. (From the 12k
  idle-timer and signing self-reviews, 2026-12-23.)
- [ ] **H16.** A check that refuses a committed `*.profraw` (an LLVM profile a test run
  writes in its working directory): one reached main's merge from `speed`
  (2026-12-23); `.gitignore` now ignores them, and the test that wrote it should write
  under `build/` (`LLVM_PROFILE_FILE`). (The lead, 2026-12-23.)
- [ ] **H65.** For the benchmark suite: a lock for its databases; `built.py` prints the
  lines that `judged.json` needs, or a commit check says when a server's sources and its
  judgement have come apart; `servers/build.py aspnet` without Windows (until then both
  are copied: `plan/briefs/linux-baseline.md`); `suite.py` runs one server twice, as its
  own control; `conformance.py --times N`, which counts passed, failed and no verdict; the
  sweep's decision as a function, with a simulation of its errors. (12r load tool and
  servers self-reviews, 2026-12-29.)
- [ ] **H63.** `ab_headers.py REV PROGRAM.cpp`: a header library before and after a change, by
  its output, its object file, its compile time and its instructions. Five commands by hand
  for the theme engine's template. (From the 12o theme-studio-two self-review, 2026-12-24.)
  It also compares the printed lines of a sweep over the same inputs: how many differ, the
  largest differences, the time. And `precheck` compiles the changed `.cpp` files with
  Clang (`-fsyntax-only`): a gate of 12 minutes failed on a warning that GCC lacks. (From
  the 12o wide-themes self-review, 2026-12-25.)
- [ ] **H61.** A mode of the bench runner for a quiet window: a list of binaries and filters
  in, one table of median and range with the load out; it reads a Windows program's CRLF.
  `window.sh` and `summary.py` were written by hand and changed between two windows. (From
  the usage-windows self-review, 2026-12-24.) An entry has an environment of its own
  (`LD_PRELOAD`, `GLIBC_TUNABLES`), and any number in a line can be taken, not only
  `ns/op`. (From the usage-linux self-review, 2026-12-24.)
- [ ] **H60.** `tools/perf/uprof.py bench --filter` with a space in the text fails: uProf
  splits the program's arguments, the benchmark prints its usage, and the tool says only
  "the benchmark did not finish under uProf". It should quote the argument, or refuse the
  text at once; and show the program's standard error. Names in `rio_bench` cannot be
  chosen without a space, so a copy with other names was built. (Windows PC's batch 13b,
  2026-12-24.)
- [x] **H82.** `footprint.py diff --symbols --by-component`: the difference summed for
  each component, below the symbols; those that share a namespace have one line. (Write
  levels 3 self-review, 2026-12-31.)
- [x] **H83.** `benchmarks/suite/count_runs.py`: what a machine on Hyper-V does for one
  request, by its own counts and by the hypervisor's (0292, "What stops the machine" and
  "Step 9 on the same host" rest on it). When `suite_check.py` refuses to run, or nothing
  has a result, it ends with 2 and prints no table; `count_runs_test` holds that, on
  played files. It gives the numbers of step 9's run again from its files; a new run on
  Hyper-V has not been made with it since it moved. (13g step 9 self-review, 2026-12-31.)
- [x] **H84.** A new worktree finds the disk of the databases' machine without a link
  made by hand: `machine/place.py` looks in the checkout's own `build/databases-machine`
  and then in the main checkout's (`git rev-parse --git-common-dir`). A link whose target
  is gone counts as no disk. When neither has it, both are named, with the command that
  makes it in the main checkout. (13g step 9 self-review, 2026-12-31.)
- [x] **H85.** Two tests of the suite no longer hang on who has the processor; both had
  failed in a round of checks at a load of 9 to 13 (2026-12-31). `suite_long_test` asks
  for its looks itself: its watch's thread looked every 10 ms, and a `stop()` that came
  later than that found one more. `load_result_test` plays the runs whose times are mostly
  the tool's own (`load_played_page`, `benchmarks/suite/load/tests/played_page.cpp`) where
  it crowded a real processor. The suite's 19 tests that start no built program passed
  three times each beside eight busy programs on four processors, so no other was changed.

Done:

- [ ] **H17.** `lock.py run -- CMD` refuses at once, naming the tool, when CMD is one that
  takes the lock itself (`bench/collect.py`, `perf/ab.py`), instead of deadlocking; the
  measure skill says so, and a worker wrapped one anyway. (12g display, 2026-12-24.)
