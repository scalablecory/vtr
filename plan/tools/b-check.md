# Tools: B. check.py test, build and list

## B. check.py test, build and list

*24 done: [in full](../done/tools.md).*

- [x] B62. check.py test --users NAME [-p PRESET] runs the tests of the programs that a component is... (done: plan/done/tools.md)
  - [ ] A C++ twin that counts them in one of several tests of one program is not found by
    this: only the test with the shortest name of that program is picked. (Tools batch 26,
    2026-12-28.)
- [ ] **B106.** `check.py test` prints a panic's message as the first line of a failed
  test. (QUIC's streams from a pool, self-review, 2027-01-02.)
- [ ] **B105.** `precheck` of a library that gained a destructor or a static links the
  32-bit probe first (`freestanding_link_probe` on qemu-cortex-m and qemu-riscv32). (TCP's
  buffers from the pool, self-review, 2027-01-02.)
- [ ] **B102.** `done` says of a failed test whether main prints the same, by running that
  program from main's build where there is one; and `gate --presets P --only tests` counts
  the components that it skipped in its last line. (Quiet connection and larger QUIC
  datagrams self-reviews, 2027-01-01.)
- [ ] **B103.** `tools/probe.py` with two revisions of a library that has sources, over the
  same seeds: the time for each seed, and how many end sooner, later and alike. (Larger
  QUIC datagrams self-review, 2027-01-01.)
- [ ] **B104.** `check.py test --changed-sources -p PRESET` runs the tests whose own files
  changed, `--never-ran` those without a result on this branch; and `done` prints a batch
  that is too wide for it in pieces, each under ten minutes, where it left out 1,309 tests
  of 69 components. (Out of memory self-review, 2027-01-01.)
- [ ] **B66.** `done` names its skipped tests with their reasons, and a skip for want of a
  curl with HTTP/3 names `VTR_CURL_H3`; `probe.py --like T --link L` has L's include
  folders too, or its help says that it has not. (12r every core HTTP/2 self-review,
  2026-12-29.)
- [ ] **B65.** `check.py` runs what `done` left out, by name, one line for each part; and
  `done` names a hand-run test that reads a file (`conformance.py` for the shops'
  `main.cpp`) where it says today that no known test does. (From the self-reviews of vtr's
  shop, 2026-12-29.)
- [ ] **B64.** Three from the PC's lead and the self-review of every core on Windows
  (2026-12-29):
  - [ ] `check.py test NAME --repeat N --at REV` runs a test N times here and at another
    commit, and prints both rates with the values that failed (`iocp_quic_test`: 4 of 12
    and 4 of 12). On windows-clang it waits while over 3,000 ports are in `TIME_WAIT`.
  - [ ] `check.py done` takes a failure that is on main too as known when the plan names
    it, and says so in its last line.
  - [ ] `check.py test` finds the private curl with HTTP/3 (`VTR_CURL_H3`) by itself where
    a machine's file names it: `hello_web_qemu` skipped that part in four rounds.
- [ ] **B63.** `check.py done` ends the children of a step that it stops: twice the tools'
  own tests ran on after it had ended. It gives that step the time that it last took, or
  says at the start that it will not fit (167 s for 1,577 tests, beside other work). (From
  the self-review of the shop's two servers, 2026-12-29.)
- [ ] **B60.** `check.py run EXAMPLE [-p PRESET]` builds one example and runs it: three
  workers wrote a script for it. (From the 12m storage series self-review, 2026-12-24.)
- [ ] **B4.** What a header change reaches, before a build. (From the 12g page-heap chunks
  self-review, 2026-12-16; also 12g (i1) stack tables and (i3) lists and bitmaps,
  2026-12-16; 13j E8 sweep, 2026-12-14: the census built the whole linux-gcc tree.)
  - [x] check.py includers HEADER (units, targets, build steps), check.py affected-tests HEADER (--names... (done: plan/done/tools.md)
  - [ ] `test --dependents NAME`: the tests of every component that links it. A core
    library's is most of the tree, so it prints the count first and refuses above a
    limit (300 build steps, where `check.py test` warns today) unless `--yes` is given.
- [ ] **B5.** `check.py build` plans explicit targets with the existing `test --plan`
  machinery: build-only consumers and link probes report their named scope without
  borrowing a CTest registration or falling back to a whole-tree target; a gate's plan
  shows component-all and standalone dependency consumers before it runs. (From the
  adapter lifecycle self-review, 2026-12-20; also selected source-wait, 2026-12-21.)
- [ ] **B6.** A named test's result query: the preset's registered command, build
  target, recorded status and exact elapsed time, for one test on several presets with
  the load beside each (`check.py test --time NAME -p A,B,C`, `ci.sh build-test --show
  REGEX`), a recorded result told apart from a current one. (From the KVM DNS limits
  self-review, 2026-12-19; also 12d throw-capture, 2026-12-14; 12g sim-week time,
  2026-12-21.)
- [ ] **B11.** `check.py hosts TARGET [--build]`: list and build every host a target is
  defined for. (From the mDNS and IPv6 self-review, 2026-12-23: a missing Linux alias
  failed the gate after the edited hosts passed.)
- [ ] **B12.** `check.py labels LABEL`: every place under `tools/` that selects or
  excludes a ctest label. (From the QUIC/HTTP/3 suites self-review, 2026-12-23.)
- [ ] **B14.** `check.py test --plan` establishes CTest metadata freshness, or reports a
  stale registration, before listing prerequisites, still building and running nothing.
  (From the capacity-contract owner self-review, 2026-12-19: after a registration moved,
  an old image label remained until a named build.ninja refresh.)
- [ ] **B16.** Test names and filters: a quoted filter with a space stays whole, `*`
  matches as a glob, globs in test names (`m1_sim*`). (From the IGMPv3 and link-local
  self-review, 2026-12-16; also 12g (i3) lists and bitmaps, 2026-12-16.)
- [ ] **B17.** `check.py test` passes a case filter through to a test run inside a
  network namespace wrapper (the TAP tests). (From the 13j Packet devices self-review,
  2026-12-14.)
- [ ] **B18.** `check.py test --component-set` leaves out footprint tests (which build
  images) and prints its step count before building. (From the 12g (i) table limits
  self-review, 2026-12-17.)
- [ ] **B19.** `check.py test --from-log LOG -p PRESET` reruns another run's passed
  tests on a new preset. (From the 12g (i) table limits self-review, 2026-12-17.)
- [ ] **B20.** `check.py` prints a built target's binary path. (From the buffer ring
  growth self-review, 2026-12-18.)
- [ ] **B21.** `check.py build` warns when a source changes while it builds (a baseline
  built under an edit is not a baseline). (From the 12g (c) no-MMU region self-review,
  2026-12-17.)
- [ ] **B23.** An explicit-executable Ninja build-check probe: given an installed
  executable, its resolved path and full version, the owned fixture's dry-run explanation
  and the build-check verdict, without installing or choosing a tool. (From the cold
  build-check self-review, 2026-12-19.)
- [ ] **B24.** `test_check_build.py` runs real `ninja -n -d explain` on its fixture, so a
  change in ninja's wording fails loudly. (From the 13h split-tooling self-review,
  2026-12-14.)
- [x] **B67.** `check.py done` gives no new seeds to a program that breaks its rules on
  purpose, and names it among what it left out. A test says so by a line of its source,
  `// Breaks rules on purpose`, an example by its expected output ("seed 2 breaks the
  rule"). Of the 8 programs with a `sim::search` that were built here (some 20 were not),
  ten new seeds broke a rule in four: `simulation_story_test`, `simulation_search_test`,
  `simulation_asked_test` and `simulation_pizza_runs`, and each is marked. (Phase 16, a
  QUIC server's one socket, 2026-12-29; again in the write levels, 2026-12-31; twice on
  2027-01-01.)
- [ ] **B68.** `check.py done` finds a Python tool's tests as the commit checks do, and
  doesn't say "passed" when it ran none (`benchmarks/suite/*.py`: at 050232000 it ran
  none). (12r TechEmpower self-review, 2026-12-29.)
- [ ] **B69.** `check.py precheck` without a name takes the components that the branch
  changed, as `done` does: a CHANGELOG line that `sync` lacked cost a whole `done`. (12r
  every core of an image, self-review, 2026-12-29.)
- [x] **B70.** `check.py done` names the command of `conformance.py` when a server of the
  benchmark, or a library that vtr's shop links, changed. (12r suite in one command,
  self-review, 2026-12-29, and 12r databases and batch, 2026-12-30.)
- [ ] **B71.** `check.py done` names, before it starts, the mutation entries of the branch
  that survived their last run, instead of failing on them after seven minutes.
  (`web::serve` with HTTP/3 on every core, self-review, 2026-12-29.)
- [ ] **B72.** `check.py done` runs its picks before it compiles users, or keeps 30 s for
  them, and doesn't run again what passed by name at this tree. (12r shares and queue
  self-review, 2026-12-30.)
- [ ] **B73.** The tests of images that run a shared contract read that all of its cases
  hold, and not how many there are: a new case broke two of them. (The same.)
- [ ] **B74.** The suite's `load` keeps the scratch program `burst`: so many new
  connections in one second, repeated, and how many had no answer. (The same.)
- [ ] **B75.** `check.py done` configures a stale build directory itself in place of
  failing at the end: a merge that changed `CMakePresets.json` cost a second run. (The
  same, its section on HTTP/3 and the duplicate ACK.) It looks for one before it starts a
  test: 4 min 57 s were lost again. (Rooms over HTTP/1.1 self-review, 2027-01-01.)
- [ ] **B76.** A benchmark of `tcp`: a megabyte over a lossy line, 1,000 seeds, the mean
  and the spread at 1, 3 and 10 %, to compare two revisions. (The same.)
- [x] **B77.** `check.py done` finds the tests that a changed Python module reaches through
  the scripts that import it: `database.py`'s change broke seven of the clients' tests for
  two hours. (12r databases and batch self-review, 2026-12-30.)
- [x] **B78.** `mutate.py --union` takes the merge base and names the entries that one side
  deleted, in place of bringing them back. (The same.)
- [ ] **B79.** `check.py test --repeat N` tells each run as it ends: 24 runs that a limit
  cut off said nothing. (12r suite-ends self-review, 2026-12-30.)
- [ ] **B80.** `conformance.py` and `suite.py` say which data folder they use, and that
  another program has it, when `VTR_BENCH` is not set. (12r card-shares self-review,
  2026-12-30.)
- [ ] **B81.** `check.py done` runs the changed tests labelled `build-nothing` in an export
  of the commit without a `build/` too, and names by name the users of a change that it
  leaves out: four of seven such tests failed after the merge. (12r suite-contract and
  round-trips self-reviews, 2026-12-30.)
- [ ] **B82.** `check.py test` prints the number and the names of the unittest cases that
  skipped: a new case skipped in three runs and counted as passed. (12r more-connections
  self-review, 2026-12-30.)
- [ ] **B83.** `check.py` prints the sockets in TIME_WAIT beside a test that failed on a
  port that was taken. (12r open-connections self-review, 2026-12-30.)
- [ ] **B84.** `commit_checks.py --no-build` leaves out what compiles (the mutants, the tool
  tests) and says so, for a commit made while the machine measures: nine checks were called
  by hand in its place, two of them wrongly. (12r four-words self-review, 2026-12-30.)
- [ ] **B85.** `check.py removed REV`: every line that still has a name (function, option,
  constant) the branch removed since REV. Three times main's new lines used one, twice
  without a conflict. (12r one-way-to-databases self-review, 2026-12-30.) With each place,
  the check that wants it: a hazard's title in a README, a quote in `mutations.json`, a
  printed line. (Write levels 1 and 2, 2026-12-31: a rename over 203 files.)
- [ ] **B86.** `check.py done` counts the ten minutes anew after a merge of main that brought
  code: time from two merges earlier left the last one under five minutes, and two tests
  were not reached. (The same.)
- [ ] **B87.** `mutate.py --only NUMBERS` says which of the branch's entries without a verdict
  it leaves out: numbers counted by hand ran three old entries and two of five new ones. (12r
  what-stops-a-machine self-review, 2026-12-31.)
- [x] **B88.** Every build of `check.py` (so of `footprint.py diff`, `test` and `gate` too) and
  of `run.py`'s stages waits, with a line that says for whom, while another `ninja` builds in
  the same build directory (`tools/build_turn.py`): ten minutes at most, in a stage's own
  time, and then it fails and has built nothing. Two at once lost the record of a link,
  and the diff failed with "still out of date". What has ended holds nothing: the turn is a
  lock of the kernel's, and a ninja without it (by hand, or of a killed `check.py`) is
  looked for among the processes. Not seen: a ninja by hand that begins after ours, and the
  builds in directories of their own (the standalone build, packages). (Hyper-V lanes 1 to 4
  self-review, 2026-12-31.)
- [x] **B89.** `check.py done` adds up the parts that passed at the same files, so that a run
  its budget stopped goes on instead of starting again: its tests since B95, its mutation
  entries by their proofs, and the four checks before the tests (without a build, quoted
  test cases, `precheck`, users compiled) each by itself. Three of the four read the whole
  tree, so after any repair they run again; "users compiled" reads code alone, and runs
  again only when the code changed. (Write levels 3 self-review, 2026-12-31.)
- [x] **B95.** A result in the shared store gets the fingerprint of its own checkout's
  inputs, when it is recorded (`tools/ci/history/record.py`), or `''` when that cannot be
  told: no row stays open. Before, whoever asked next filled in all open rows by the input
  lists and flags of its own tree. So `done` counted a test as passed that had never run
  with the flags of its checkout (`OneStoreForAll` in `tools/tests/test_history.py`), and a
  second `done` chose 47 tests again that had passed at the same commit. Fingerprints
  from before (`fp-1`) count for nothing: the first `done` of a worktree after the merge
  knows no pass, and `mutate.py --unproven` says "passed at other code" of each entry until
  it runs again. Older tools go on writing into the same store, which keeps its version.
  Recording costs a `check.py test` that builds a test 1.2 s (3.9 s, not 2.7 s, for
  `core_test`). (Tools H83 to B94 self-review, 2026-12-31.)
- [x] **B90.** `commit_checks.py` runs the release step of each component whose public headers
  the commit changes (`check_release.py --of FILE...`): a sentence in the worker's file did
  not bring it forward twice. One call reads the presets for all of them, so a commit of
  one component takes 3.8 s instead of 3.2, and one of five 4.4 s instead of 3.2 (fat, dns,
  qr, tcp, wav, a comment in a header of each, the same twice). (The same.)
- [x] **B91.** The command that `check.py done` leaves to its reader (`conformance.py`) comes
  with the build that it needs, and `conformance.py` refuses a program of this checkout's
  `build/PRESET` that ninja would build anew: it said "passed" of an old `shop`. With
  `--built-elsewhere`, which that command had, it still asks it, and its last line says
  that the program is old: a long run of the suite passes that flag and has looked at its
  programs at its start. (Rooms step 1 and write levels 4 self-reviews, 2026-12-31.)
- [ ] **B92.** `sim::search` says when few of its runs differ from each other (below one in
  ten, say), and what to put into a run's note. (The same.)
- [x] **B93.** `mutate.py` prints, below a survivor, the callers of the function that it
  changed, and asks through which of them no test came (`tools/mutate/callers.py`): twelve
  at most, those of its own component when there are more. By the name alone, so a call
  through a pointer is missed, and another function of the same name adds its own. Of 120
  entries drawn at random 94 had such a list, 8 had no caller, 9 a name like `value` with
  too many calls, and 9 changed no function. (The same.)
- [x] **B94.** `readme_image.py measure` takes a page with conflict markers in the lines that
  it writes itself, and writes them anew. It did so before: a merge of two changed copies
  of the showcase, with and without the base's lines, came out as the page. Nobody knew,
  so its help says it now and a test holds it. New is that a conflict outside those lines
  is refused with its line; before, it said "rewritten" and left the markers. (Write
  levels 4 self-review, 2026-12-31.)
- [x] **B96.** A test that ended with 0 and did not judge everything is no pass
  (`known_skips.NOT_WHOLE`, `tools/tests/test_not_whole.py` with a real ctest): a skip
  below ctest, whose lines have the number of the test before them; a script's
  `SKIP: why`; a Python test's `OK (skipped=1)`; a test that a CMake file disabled, which
  ctest ends with 0 and nobody chooses any more (the five on linux-gcc have a twin that
  runs their program in a network namespace, and who names one is told which); and a name
  that ctest doesn't have. `run.py` and the history of runs now see a case that skipped
  inside a passing program, by ctest's JUnit file. Over the 17,744 kept logs of passed
  runs, 36 change, all rightly: 7 of `load_server_cpu_test`, 29 of 14 disabled tests.
  `check.py test --repeat` goes on after a skip and counts passed, skipped and failed
  runs. (Shares' tests self-review, 2026-12-31.)
- [x] **B97.** `mutate.py --check-spec` names, in a `[note]` with the command that runs them,
  the branch's entries whose text no run has passed: new ones, and those whose quote is
  newer than their last verdict. `commit_checks.py` shows the line, and the commit goes
  on. (Write levels 4, HTTP/2 self-review, 2026-12-31.)
- [ ] **B98.** `mutate.py` gives a file its old time back when its text is the old one again,
  so that programs built before stay current (after a run on the load tool the suite
  refuses the built `load` as out of date). First a look at what ninja then believes of the
  mutant's own objects: a stale one is worse than a build. (12r the kernel's part
  self-review, 2026-12-31.)
- [x] **B99.** `tools/more_seeds.py TEST --seed N --at REV` says whether another commit
  breaks at the same seed (2027-01-01). And the stories of the random tests of rooms over
  HTTP/1.1 and HTTP/2 hold what the client got, when a rule about the whole answer breaks.
  A rule that breaks while a handler still writes has no such line.
- [ ] **B100.** `header_users.py` keeps which sources passed with which inputs, as the tests'
  ledger does, and goes on where the last run was cut: `done` gives it 45 s, begins at the
  first source each time, and so never ends for a change under six components (180
  sources). Until then `done` names the command for the rest, with its time. And for a
  source that only a compile-fail test compiles (`http2_rooms_refused.cpp`,
  `web_server_refused.cpp`) it names that test, by its label `compiler-contract:SOURCE`,
  rather than "no configured preset". (QUIC's batches self-review, 2027-01-01.)
- [ ] **B101.** `check.py test NAME --with COMPONENT[,..]@REV`: the working tree's test against
  the named components of a revision, with the failed checks printed: "red on the old
  code" was asked for ten times in one batch. `tools/probe.py --at REV` does it for one file
  and refuses an include by a relative path. (The same self-review.)

Done:

- [ ] **B29.** `check.py test --component NAME --no-footprint`: a component's tests without
  its footprint builds, for a test-only change. (Phase 11 leftovers self-review,
  2026-12-27.)
- [ ] **B30.** `check.py list --tests` marks which names are ctest cases and which are
  built programs: for web-json it named `web_json_check`, while the case is
  `web_json_check_runs`. (From the 12i batch 1 self-review, 2026-12-28.)
