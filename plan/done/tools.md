# Tools: what is done

Moved word for word from [the open file](../tools.md), which had all buckets until
2026-12-28.

The items came from phase 13h on 2026-12-14 with the owner's approval
([the reorganization](../reviews/2026-12-14-plan-reorganization.md), change 2), word for
word; the ones nested under Q1 there are top level here (shifted left by two spaces).
They were triaged on 2026-12-23 (no script or build ran for it): grouped by tool, each
with an id, and what was done shortened to what landed. The full text of every request
before the triage is `git show bb844ffd4:plan/tools.md`.

## A. mutate.py and mutation specs

- [x] **A76.** The pass that compiles each mutant before a run ends after 3 minutes
  (`LIMIT` in `tools/mutate/compile.py`), counts the mutants it left, and their oracles'
  builds compile those. It had taken over 12 minutes for 58 entries on one header whose
  test has many files (12m G, `service_browser`, 2026-12-27), before any verdict and
  outside the run's own limit. That the run compiles them again was not seen: for 4
  entries of `net-config` (6 files each) the pass took 1 min 47 s and the run after it
  19 s, with every one of its compiles from ccache; for 10, the pass left 2 and all ran
  in 4 min 26 s, each file compiled once. One file of the test instead of all saves
  nothing in the sum, and finds a mutant that does not build later. The pass also
  configures a build folder first that its preset has left behind (N147): it would have
  compiled with the old options, and the build after it again with the new.
- [x] **A74.** `mutate.py --spec PROPOSED --append-to SPEC --skip-proven` appends the
  entries that an earlier run killed at unchanged code and runs the others alone: a batch
  had run 45 killed entries twice for want of the option's name. (QUIC tests, 2026-12-25.)
- [x] **A70.** While `mutate.py` runs in a checkout, or a killed run has left a mutant
  there, `commit_checks.py` checks nothing and refuses (exit 2), naming the run and the
  command that waits for it. A run compares git's ids of its mutants with the index and
  with the commits made meanwhile when it ends, also when it was stopped: a staged or
  committed mutant is a `[FAIL]` with the file or the commit, and the run fails;
  `--restore` says it of a killed run (`tools/mutate/staged.py`). (2026-12-25;
  `tools/tests/test_mutate_held.py`, `tools/tests/test_commit_checks.py`.) (From the 12m
  memory-and-the-core self-review, 2026-12-25: it happened, and was seen by luck.)
  - [x] A session's plain `git add` or `git commit` is refused too, by a hook on its shell
    commands, `tools/hooks/no_commit_beside_mutant.py` (the owner, 2026-12-25: "you may
    add that hook"; `tools/tests/test_no_commit_beside_mutant.py`).
- [x] **A71.** `mutate.py` compiles each mutant once. The pass before the oracles was a
  second full compile of each; it now runs the build's own command through the same
  ccache, so the oracle's build and every later run at the same code take the object from
  there, and four mutants compile at once (`-j N`), each shown to its own compiler at the
  file's own path (`tools/mutate/shown.py`). The oracles still run one after another, on
  the mutant written into the file. Forty entries of `gheap` in a built tree with an empty
  cache: 4 min 32 s before, 1 min 55 s now. All 256 entries of `linalg` and `gheap`: 11
  min 51 s, and 7 min 21 s when run again; the old tool took 21 min 34 s in a tree not yet
  built, where it could compile only 66 of them ahead. The three runs gave each entry the
  same verdict, the eight survivors included. (Load 4 to 8, on 32 threads; 2026-12-25. The
  same self-review.)
- Under "A39. How many of the tree's entries build at all is unknown beyond A38's 36":
  - [x] A sample of five specs (e1000, fat, uri, http3, web-app; 242 entries): 227 build,
    none does not, and 15 of web-app's were not checked (A40). So A38's 36, which
    `--check-spec` finds by reading, may be most of it; a fault of another kind at a rate
    under about 1 in 75 would not have shown. About 2 s an entry on the PC. (Batch 6,
    2026-12-23.)
- [x] **A69.** `mutate.py` refuses a selection that likely takes over 10 minutes before it
  starts, not only one whose low end does, and prints the command for a part that fits:
  the specs that fit whole, else the first entries of one by index (`estimate.part`).
  "Likely" is the middle of what was measured and the low end of the rest: the high end of
  a guess is often several times too high (A35), and would refuse runs that fit. So a run
  of guesses can still meet the limit of A36, which stays. (The Windows PC's tools batch
  12, 2026-12-25; from the lead's task.)
- [x] **A18.** `mutate.py --only new` and `--only branch` without `--spec` select from
  every tracked spec what this tree, or the branch, added (over several named specs they
  already did). (The Windows PC's tools batch 11, 2026-12-23; from tools batch 5,
  2026-12-15, io-prototype step 2b; also HTTP/3 follow-ups, 2026-12-22.)
- [x] **A9.** An oracle that SIGKILL or SIGTERM ended is `[INVALID]`, and its line names the
  signal: read from the status of a "cmd" and, for a "test", from a line that `check.py
  test` prints when ctest says `Subprocess killed` or `terminated` (someone sent it, or
  memory ran out). A crash of the test's own (SIGSEGV, SIGABRT) is still a kill, and a
  mutant that hangs until a limit is still `[INVALID]`, as before (`.claude/rules/tests.md`).
  Which committed kills were such a signal cannot be told: a spec records no output, and
  `build/mutate/proven.json` only the verdict. The PC keeps 3,846 test logs of six
  worktrees, and one shows such an end (`sync_model_test` on linux-tsan, 2026-12-22).
  (2026-12-23; `tools/tests/test_check_ended.py`, `test_mutate_oracle.py`.) (From the
  Windows PC's NetVSC, VMBus, heap and shim self-reviews, 2026-12-22.)
- [x] **A12.** `mutate.py --rerun-failed [FILE]` runs the entries that did not pass in the
  last run here, or in the run that wrote FILE, on that run's preset and `--timeout`, as
  their specs have them now. (2026-12-23; `tools/tests/test_mutate_verdicts.py`.) (From the
  11b stream prototype self-review, 2026-12-18; also 12g (i2) connection chunks,
  2026-12-16.)
- [x] **A13.** An `[INVALID]` line says the first build error also when the oracle's build
  found it (the compile pass already did), and `--show-output` prints the end of the
  oracle's output for an entry that did not pass. (2026-12-23;
  `tools/tests/test_mutate_oracle.py`.) (From the 12d host-options self-review,
  2026-12-14; also --only branch, 2026-12-15.)
- [x] **A14.** A run writes each verdict as it is known to a file in
  `build/mutate/verdicts/`, one format for A12 to A14 (`tools/mutate/verdicts.py`); the
  last 10 files stay, with at most 16,000 characters of output for an entry that did not
  pass. There is no progress line per entry under `--quiet`: the file is the progress.
  (2026-12-23; `tools/tests/test_mutate_verdicts.py`.) (From tools batch 5, 2026-12-15: a
  run piped through `tail` and stopped at its timeout lost every result.)
- [x] **A21.** What builds refuses to start (exit 2) while the checkout's `mutate.py` lock
  is held, or a killed run's original is left: `check.py build`, `test`, `gate` and
  `precheck` (and through them `footprint.py`'s head build and `readme_image.py`), the
  tiers, `run.py ctest` and the building stages of `ci.sh`, `campaign.py` and
  `coverage.py`. A process below the run itself goes on, so its own oracles build
  (`tools/mutate/held.py`). Not covered: a mutation run that starts while a build is
  already running, `check.py lint --fix`, and `cmake` or `ninja` typed by hand.
  (2026-12-23; `tools/tests/test_mutate_held.py`.) (From the caller-arenas self-review,
  2026-12-13: a clang tree build was lost to a mutation run on the same sources; also tools
  batch 5, 2026-12-15: an image build ran beside a mutation run, and the first aarch64 diff
  reported `.rodata` +2,128 where a clean build gives +32.)
- [x] **A22.** After its last oracle, also when a signal or the limit stopped it, a run
  compares each file it mutated with what it was: a mutant left there is replaced, and
  another program's text stays and fails the run. It names the other files that changed
  meanwhile (documents and specs aside), and keeps a text that was written over a mutant.
  It does not rebuild: a line says that `build/` still holds the last mutant's programs.
  (2026-12-23; `tools/tests/test_mutate_held.py`.) (From the mutate-lock tools
  self-review, 2026-12-15; also 12g Linux mDNS, 2026-12-16: the last mutant's binary stayed
  built and confused hand runs of netns tests.)
- [x] **A61.** An oracle that skips on this machine (exfatprogs is missing on the PC) no
  longer makes `mutate.py` refuse the selection: its entries are left out, `[SKIPS HERE]`
  gives the test's own reason, a line names the entries, the summary counts them, and a
  run whose other entries passed exits 4. No script reads that status: `ci.sh`,
  `commit_checks.py`, `check.py lint` and `move_entries.py` run only `--check-spec` and
  `--self-test`. Seen with `hello_web_hyperv_qemu`, which needs a curl with HTTP/3.
  (2026-12-23; `tools/tests/test_mutate_verdicts.py`.) (The Pi worker, 2026-12-23.)
- [x] **A0.** `mutate.py --spec PROPOSED.json --append-to SPEC` runs a list of proposed
  entries, each with its own `why`, over one baseline per oracle and appends those it
  kills. This and A6 are one option, `--append-to`: there is no `--append-batch`. The
  entries are written when the run ends, also when it was stopped or ran out of time, and
  the command it prints to go on appends the rest. (The Windows PC's tools batch 5,
  2026-12-23; asked for in the M5 dashboard-gaps self-review, 2026-12-23.)
- [x] **A6.** `--append-to` records the `"preset"` that `-p` gave (not the default, which
  an entry without the field runs on, nor for a `cmd`, which names its own), and takes
  several mutations in one call: A0. (The Windows PC's tools batch 5, 2026-12-23. From
  tools batch 5, 2026-12-16: a kvm-x86_64 `hello_web_qemu` entry written without its
  preset was refused by `--check-spec`; also 12g (i) table limits, 2026-12-17; 12g
  sim-week time and the host HTTPS handshake's L2 self-review, 2026-12-21: nine baselines
  ran for one spec.)
- [x] **A7.** `--check-spec` prints a `[WARNING]` for an entry whose `to` leaves a
  parameter or a local of a C or C++ function unused (`tools/mutate/warn.py`; it fails
  nothing). No false alarm in the tree's 8,381 entries: it names 36, and none of the 36
  builds (A38). Not named: `auto` locals, guards without `=` and names in a condition,
  which a compiler does not report either. (The Windows PC's tools batch 5, 2026-12-23;
  from tools batch 5, 2026-12-15.)
- [x] **A37.** `--check-spec` prints a `[WARNING]` for an entry of main whose `from` now
  lies in another function than where the branch left main, while the old function has a
  line with the same words in their order; and a stale entry's `why`. Over the last 40
  merges, 3,760 old entries of changed files, it names none (naming every entry that
  changed its function would have named 15, all sound); in batch 4 before its fix it
  names the two that were taken over. (The Windows PC's tools batch 5, 2026-12-23.)
- [x] **A35.** `mutate.py --estimate` raises its high end with the machine's load and says
  the load when that matters; an oracle never timed is estimated from the other cases of
  its test, else from similar oracles, whose range is widened to the guesses while fewer
  than 12 were timed; a compile check from its component's files; the cases of one test
  build its binary once. (2026-12-23; `tools/mutate/estimate.py`. The Pi worker's four
  figures, 4 to 7 times too high, came from the estimator before A5, which counted 30 s
  for every build: its branch had not merged A5. The one after A5 was too low for tests
  never timed: 12 to 32 s for 15 SD entries that took 103 s, now 15 s to 7 min, and 79 s
  to 2 min once timed. From the Windows PC's tools batches 2 and 3: 17 entries said 85 s
  to 4 min and took 10.6 min at a load of 21.)
- [x] **A36.** `mutate.py` keeps its 10-minute limit in the run, not only in the estimate:
  without `--yes` it starts no oracle after 10 minutes, keeps the verdicts it has, says
  how many entries are left and prints the command that goes on with them (exit 3). The
  17 entries of A35 ran 10.6 minutes past an estimate that had let them start. (The
  Windows PC's lead, 2026-12-23.)
- [x] **A1.** `mutate.py --since` selects by what a change can affect, not by file, and
  says per reason how many entries it selected and how many it left out; `--all-inputs`
  also runs those whose test is built from a changed file elsewhere (6af3c2a04,
  2026-12-23; the rules are in `tools/mutate/reasons.py`). Checked on the 20 recorded
  verdicts that changed in this repository (`tools/mutate/replay.py`): `--since` selects
  19, one only because the entry itself was edited, and `--all-inputs` the last. The log
  spec of the mDNS branch: 9 of its 85 old entries, where all ran. hello-web stays large
  (326 of 377), since its program is in every oracle. A narrower `--by-line`, the quoted
  line or its function, was measured and left out: it selects 11 of the 20.
- [x] **A2.** A run says its entries and cost first, and when most of them come from a
  changed oracle or build; over 10 minutes at the low end it needs `--yes` (f57e75547,
  2026-12-23).
- [x] **A3.** Every selected mutant of all specs is compiled before the first oracle, and
  one that does not build stops the run unless `--keep-going` (f57e75547, 2026-12-23).
  Before, the pass ran spec by spec and the run went on.
- [x] **A4.** `mutate.py --skip-proven` leaves out the entries an earlier run in this tree
  passed at the same entry, code, build, tools and environment, and counts them
  (9fcef3522, 6743ad10b, 2026-12-23; `tools/mutate/proven.py` says what a proof covers and
  what not). A stopped run keeps its verdicts, so the same command goes on there; with
  `--only new` it is the "already run in this tree" that was asked for. Four core entries:
  5.2 s, then 1.3 s.
- [x] **A5.** `mutate.py --estimate` gives a range from measured times: each oracle's
  baseline, build and mutants, the compile checks and the tool's own part, else similar
  oracles, else a guess, and how many entries rest on which; a wrapper of a program is no
  image (f57e75547, 6743ad10b, 2026-12-23). Measured on the PC: three unit-test entries
  11 to 33 s, took 13.0; a host and a Windows entry 16 to 42 s, 21.0; four host entries 5
  to 8 s, 5.2; three QEMU entries 10 to 16 s, 11.8. Never timed, the last two said 14 s
  and 51 s at least and took 6.2 and 12.4: the guesses' low ends are lower since. A35 is
  the miss that is left.
- [x] `tools/mutate.py --cmd CMD` and a `"cmd"` field, so a tool's unit tests can be the
  oracle; INVALID for a mutant that does not compile, no test run, all skipped, timeout.
- [x] `mutate.py --check --compile`, a per-entry `preset`, flushed output, `--union`
  (2026-12-14).
- [x] Each distinct oracle runs once on the unmodified tree first (2026-12-14;
  `--no-baseline`).
- [x] Expected survivors: `"expect": "survives"`, reported `[survives]` (2026-12-14).
  - [x] tls's survivor marked: fbdc15201 (tls #3).
- [x] `mutate.py --check-spec`, run by `ci.sh deps`, with `--since REV` and `--append-to
  SPEC` (2026-12-14); it checks the test is registered and the filter matches a case.
- [x] The tools/mutate/ package split, `--quiet`, `classify()` not reading a quoted
  timeout, `--check-spec --stats` (2026-12-14).
- [x] `--match`, `--only` and `--since` run `--check-spec` on the whole spec first
  (2026-12-14).
- [x] `--only N`: 15dc781d1 (asked by the 13j E2/E3 self-review, 2026-12-13).
- [x] `PYTHONDONTWRITEBYTECODE` for oracles and the `.pyc` deleted on write and restore
  (2026-12-14).
- [x] Each mutant's result printed as it finishes, and `--compile` (2026-12-14); the
  compile pass on in every run since 2026-12-15, `--no-compile` to skip.
- [x] `--append-to SPEC --why TEXT` records an entry only after it ran and was killed
  (2026-12-14).
- [x] `mutate.py --at REV` (2026-12-14, a worktree in `build/mutate-at/`).
- [x] A preset per spec entry (`"preset"`, looked up by `--check-spec`).
- [x] `--spec F --check` validates every `from` without building (2026-12-14).
- [x] `mutate.py --spec A,B,C` with one summary and one baseline (7e342825f); several
  `--spec` options add up (e2ad0f152). The HTTP/3 follow-ups' "several specs in one run"
  (2026-12-22) is this; its `--only` part is A18.
- [x] `--since` compile-checks first; old entries whose file or oracle changed are
  selected; one `--since REV` with no `--spec` covers every tracked spec (2026-12-15).
- [x] A flock on `build/mutate/lock` refuses a second run in the same tree (2026-12-15).
- [x] Obsolete: "`mutate.py` clears a lock whose PID is dead" (the mDNS address-line
  self-review, 2026-12-16): the lock is a flock, which the kernel drops when its holder
  dies; a stopped run is alive and still holds it.
- [x] `--check-spec` flags a `why` that says it survives without `"expect"`
  (2026-12-15).
- [x] `--list` and `--estimate`, a summary per spec as it finishes (2026-12-15).
- [x] `--since` ignores comment-only oracle changes (2026-12-15).
- [x] `--check-spec` on a review spec: `--with-patch` and `needs_patch` (2026-12-15); the
  charconv review's two CCV-1 entries carry the marker.
- [x] `--since REV` over several specs, one summary line per spec (2026-12-15).
- [x] `--ignore-added` and `--indices` (2026-12-15).
- [x] `tools/mutate/spec_text.py`, shared by `move_entries.py` and `--rename-prefix`
  (2026-12-15).
- [x] `--only 3-7,new` and `--list --at REV` (2026-12-15).
- [x] `--check-spec` names the file a moved `from` went to (2026-12-15).
- [x] `--since` reads a `check.py test NAME` command as its tests (2026-12-15: 11
  entries selected instead of 133).
- [x] `--rename-prefix OLD NEW`, and entries said to be 0-based (2026-12-15).
- [x] `--only branch` (2026-12-15).
- [x] The unclosed `open()` calls in `tools/mutate/compile.py` and `oracle.py` closed
  (2026-12-15).
- [x] A `needs_patch` entry runs on the working tree until its patch exists
  (2026-12-15).
- [x] A script mutant's timeout scaled from its oracle's baseline (2026-12-15).
- [x] Nothing an oracle started outlives it: `mutate.py` ends every process below it when
  it ends, at its time limit, and when the run is stopped or killed, and a stopped run
  says how many entries have a verdict (2026-12-23; `tools/mutate/contain.py`,
  `tools/tests/test_mutate_contain.py`). A timed-out test had kept a browser open through
  another worker's measurement (batch 1's self-review, 2026-12-23).
- [x] `--test NAME` (2026-12-15).
- [x] `--check-spec --changed`, the specs a branch touched (e2ad0f152); it answers the
  13j Block devices self-review's `--check-spec --since main` (2026-12-14).
- [x] Obsolete: `mutate.py stale SPEC` (the 0114 step 2 self-review, 2026-12-17):
  `--check-spec` lists the entries whose `from` no longer occurs (7116d9b08).
- [x] Obsolete: `--check-spec` covering `plan/reviews/*-mutations.json` (the arena
  review fixes self-review, 2026-12-17): review specs are records of the reviewed code,
  left as they are, so their stale entries are expected.
- [x] **A41.** `tools/tests/test_mutate_held.py`'s
  `test_a_killed_run_blocks_builds_until_its_file_is_restored` no longer fails under load
  ("is changing this checkout's sources" where "put them back with tools/mutate.py
  --restore" was expected; `ci.sh deps` on main at edcb4d3d5, load about 10). The killed
  run had been reaped; a child that it had just forked held the lock with it until it
  closed its files. The test now waits for the lock. With `setsid` held up for 300 ms in
  each new child the old test failed 5 of 5 times with that message, and the new one
  passed 5 of 5. (The Linux lead, 2026-12-24; the Windows PC's tools batch 12.)
- [x] **A44.** The compile pass compiles a header mutant through every unit of the
  entry's test that includes the header (ninja's recorded dependencies), four at a time,
  besides the first unit as before, so a mutant only one test source's template
  instantiation reaches is `[INVALID]` in seconds; the 10-minute refusal prints `mutate:
  run it with: tools/mutate.py ... --yes`. Tests: `test_mutate_compile.py` ("a header is
  compiled through every unit of the test that includes it"), `test_mutate_cli.py`'s
  refusal case; spec `tools/tests/mutate_mutations.json`. (The Linux lead, 2026-12-24.)
- [x] **A48.** `mutate.py --since REV --list` prints each selected entry's reason (entry,
  function, file scope, case, helper), and `--reason entry,function` runs only the entries
  whose own code changed (compared 2026-12-28, tools batch 27; a defaulted parameter added
  to a fixture still selects by helper, which is A46):
  `--since origin/main` chose all 246 http2 entries (21 to 59 min), 164 by helper, after
  `raw_peer` gained `config base = {}`, and `--skip-proven` skipped none because later
  commits touched code proven earlier. (11 h2 fixes, 2026-12-25.)
- [x] **A49.** `mutate.py --since REV --near-hunks 0`: only the entries whose quoted lines
  the branch changed, and `--skip-proven` reads the proofs of `--append-to` runs (tried
  2026-12-28, tools batch 27: an entry run from a list elsewhere has its proof): `--since
  origin/main --skip-proven` chose all 200 http3 entries (13 to 85 min), 54 for a changed
  fixture, and skipped none; a scratch script found the 13 whose lines changed (63 s).
  (11 http3 batch, 2026-12-25.)
- [x] **A51.** A closing selection that fits the tier:
  `mutate.py --since BASE --near-hunks N --only never-ran` (tools batch 26, 2026-12-28):
  the entries that the branch did not add whose quoted lines lie within N lines of a
  changed one, or whose filter names a case that changed, and those of the branch that no
  run on this machine saw pass; each of the two options works alone. It ends "M of N",
  after a list with the reason of every entry left out. For the change to `hal/rp2350`
  below, `--since` selects 14,214 entries now (14,091 because of `cmake/vtr-pico2.cmake`),
  over 14 hours, and `--near-hunks 5` 10 of them, 50 s to 3 min. An old entry that has no
  run on this machine is not `never-ran`: this machine's record is 28 hours old, and
  17,218 of 19,587 have none. Before it, `--since origin/main --skip-proven`
  selected all 307 of http2's entries (27 to 112 min), since per-item runs had proven
  entries at uncommitted code; a scratch script's near-hunk selection took 68 over three
  specs and found the one survivor. (Phase 11 review fixes, 2026-12-26.) Again on
  2026-12-27: a change to `hal/rp2350` and shared headers selected 14,158 entries, over 14
  hours, and the worker chose by hand. What is left out is printed as a list. (The Pico
  2's self-review.)

## B. check.py test, build and list

- [x] **B62.** `check.py test --users NAME [-p PRESET]` runs the tests of the programs
  that a component is in, as `list --users` picks them, and first says how long they take
  (41 for `dns` on linux-gcc). Both name each test whose script plays the component's peer
  (a class or function of its own named for it, `class DnsServer`), since such a script
  counts its messages: `list --users dns` names `hello_web_now_linux`, which was red for
  two hours after a change to `dns`. (From the self-review of what 300 bad networks found,
  2026-12-27; tools batch 26, 2026-12-28.)
- [x] **B61.** `check.py test A,B,C -p PRESET` runs the names that the preset has and
  lists the others at the end with the presets that have them (a name that none has
  fails), and takes `-k` as `build` and `gate` do. (From the 12m dns-windows and
  kept-and-drive self-reviews, 2026-12-24, as N105 and N84; tools batch 15, 2026-12-26.)
- Under "B4. What a header change reaches, before a build":
  - [x] `check.py includers HEADER` (units, targets, build steps), `check.py
    affected-tests HEADER` (`--names` for `check.py test`) and `check.py build
    --includers HEADER -k` (a census of what a changed header breaks: those objects
    alone, nothing linked), each for `-p PRESET`, in under 2 s
    (`tools/reach.py`). What they cannot know is on an `[INCOMPLETE]` line. Against what
    ninja recorded for 752 built units of five presets, 16,382 pairs of unit and
    header, none is missed. (The Windows PC's tools batch 6, 2026-12-23.)
- [x] **B9.** `check.py list --tests NAME|DIR|REGEX [-p PRESET]` prints on one line, for
  `check.py test`, the preset's tests of a component (an example or a platform too), below
  a directory, or that a regular expression finds. A list that finds nothing names the
  presets that have such a test (`m1_uefi` on kvm-x86_64 and qemu-aarch64; 3 s), and what
  `--limit` hides is counted by kind. (The Windows PC's tools batch 11, 2026-12-23; from
  the 12d host-options self-review, 2026-12-14; also 12d web router fixes and 13j Block
  devices, 2026-12-14; workers' self-reviews, 2026-12-13; 12g display, 2026-12-15; 12g
  Linux mDNS, 2026-12-16; 12g cost recovery, (c) no-MMU region and 0114 steps 5–6,
  2026-12-17; the host HTTPS handshake's L4 self-review, 2026-12-22.)
- [x] **B10.** `check.py list --exact async-io` lists every test that the component's CMake
  files add, whatever its name, and takes `-` and `_` for one another in a test's name. The
  interim line in `.claude/agents/vtr-worker.md` ("a hyphenated component's tests use
  underscores and are not found") can go; it is the lead's file. (The same batch; from
  tools batch 5, 2026-12-15.)
- [x] **B7.** `check.py test --show REGEX` prints a test's matching output lines after its
  status line, whether it passes or not (at most 40; not with `--repeat`), and every
  failed `CHECK_EQ`'s values are in the summary: under `ctest -V`, whose lines begin with
  the test's number, the values, the failed cases' names and a sanitizer's frames had been
  lost. (The Windows PC's tools batch 10, 2026-12-23; `tools/tests/test_check_show.py`.
  From the 12g event-log self-review, 2026-12-15; also 12g event-log wiring, 2026-12-15;
  12g small-pools, 2026-12-17, asked again by the (h) web-app twins and (c) self-reviews.)
- [x] **B8.** `check.py test` names the signal that ended a test, its own crash apart from
  a signal from outside, a kill for memory, and each test's peak resident size. (The same
  batch; `tools/memory_use.py`. A kill for memory is a rise of `oom_kill` in /proc/vmstat
  during the run: the whole machine's count, so it does not prove whose process it was,
  and no real one was provoked here. The peak ends each test's log. From the Windows PC's
  NetVSC, VMBus, heap and shim self-reviews, 2026-12-22; also 12g (h), 2026-12-17.)
- [x] **B13.** The logs of failed configures, builds and gate steps are kept as failed
  tests' are, named for the time and a build's targets, the newest five of each preset,
  and the failure's line names the copy. (The same batch. From the native TCP close
  self-review, 2026-12-20.)
- [x] **B15.** `check.py test` says which presets register a test that this one does not
  (it still fails), and names a preset given as the test and a test given as FILTER. (The
  same batch. From tools batch 5, 2026-12-15.)
- [x] **B26.** `ci.sh deps` checks the test labels of linux-gcc and of every configured
  no-OS preset (`build_target_labels.py --configured --check`), and that a test's targets
  make each file of the build tree its command names, images that a POST_BUILD writes
  included. None of the 3,485 tests of linux-gcc, linux-clang and the five no-OS presets
  lacks one. A file that a script finds by itself is not seen, and a preset that is not
  configured, or predates a CMake change, is a `[skip]` line. (From the Windows PC's
  tools self-review of batch 3; batch 6, 2026-12-23.)
- [x] **B1.** `check.py test` and `build` build a whole tree only when asked. Every test of
  the Linux and no-OS presets names its targets (before, 87 of kvm-x86_64's 258 did not);
  `test` announces over 300 steps and refuses a whole tree of over 600 without `--full`,
  naming the tests that need it; `build` without a target needs `--all`; an unconfigured
  preset is said, with its steps; `check.py list` marks image-building tests. A refusal
  exits 2, which `mutate.py` never counts as a kill. (2026-12-23;
  `tools/tests/test_check_ask.py`.) (From the 12d HTTPS-on-host self-review, 2026-12-14;
  also the workers' self-reviews, 2026-12-13: a one-driver worker built 2706 targets,
  939 s, and the whole clang tree, 1841 s, for 5 tests; 12d web router fixes, URI and
  arenas and throw-capture, 2026-12-14; 12g log, 2026-12-15; 12g (i2), 2026-12-16; 12g
  small-pools and (f) paged pools, 2026-12-17; cold-prerequisite, M5 trace-lifetime and
  no-GC probe, 2026-12-19; 11b app buffer waits, 2026-12-21.)
- [x] **B2.** `check.py test NAME --repeat N [--load K] [--before DIR]`: one line with the
  passes, min/median/max time and the load, every failed run kept, a past revision's
  binaries in turn with this tree's; QEMU tests included. (2026-12-23;
  `tools/tests/test_check_repeat.py`.) (From the Windows PC's 13g and 13i self-reviews,
  2026-12-22; also the load-failures self-review, 2026-12-13; tools batch 5, 2026-12-15;
  0114 step 3, 2026-12-17; the host HTTPS handshake self-review, 2026-12-21.)
- [x] **B3.** `check.py test` over several presets in one call (`-p A,B`, `-p no-os`), one
  line each, without the tests a preset does not register. (2026-12-23;
  `tools/tests/test_check_ask.py`.) (From the Windows PC's NetVSC, VMBus, heap and shim
  self-reviews, 2026-12-22; also tools batch 5, 2026-12-15; 11b app buffer waits,
  2026-12-21.)
- [x] **B22.** `check.py build --at REV --out DIR TARGET...` builds a past revision's
  binaries in a temporary worktree, for `test --before DIR`, `insn.py --base-rev REV` and
  `bench/collect.py --ab-rev REV NAME`. (2026-12-23; `tools/tests/test_build_at.py`.)
  (From the 13j E7 self-review, 2026-12-14; also request bodies stream and tools batch 5,
  2026-12-15; io-prototype step 4, 2026-12-16; `default_pool` give-back, 2026-12-17;
  buffer ring growth, 2026-12-18; the host HTTPS handshake self-review, 2026-12-21.)
- [x] **B28.** `check.py list` is `tools/listing.py`, a pure move out of `tools/check.py`
  (1,861 lines, 1,681 after it), as `gate.py` and `reach.py` were; its options and output
  stay. (The Windows PC's tools batch 12, 2026-12-24.)
- [x] **B25.** A test that `tools/check.py` runs past its time limit ends with all it
  started, as does what a finished one left behind (Linux: `tools/mutate/contain.py`, for
  every run with a limit; builds have none). Before, only ctest ended and the test ran
  on. (2026-12-23; `tools/tests/test_check_run.py`.) (From the Windows PC's tools
  self-review, 2026-12-23.)
- [x] `check.py build` takes comma-separated targets (`tools/tests/test_check_build.py`).
- [x] `check.py build`'s still-dirty check covers custom steps (7e342825f).
- [x] `check.py list --exact NAME` (2026-12-14).
- [x] `check.py test --skip-missing`, `--component-set A,B`, `--like WORD` and `build
  --lib A,B` (b02d447b8).
- [x] Obsolete: `check.py test --component NAME -p PRESET` skipping the tests the preset
  does not register (the arena review fixes self-review, 2026-12-17): `--component-set`
  takes only those the preset registers (b02d447b8).
- [x] The filters said to be substrings in the usage (2026-12-15).
- [x] Obsolete: "the help says how the case filter is matched, and a filter that matches
  no case is an error" (the core/arena review's self-review, 2026-12-17): the help says
  FILTER is a substring, and a harness run in which no test case ran fails (d8951c63e).
- [x] `check.py test --plan`: the build steps each named test adds (2026-12-15).
- [x] `check.py test` keeps a failed run's log as `NAME.failed-YYYYMMDD-HHMMSS.log`
  (8ddaca90b).
- [x] **B27.** `check.py test` runs CMake, when a CMake file changed, before it chooses the
  tests and their targets; `-p A,B` already did, one preset did not
  (`tools/tests/test_check_old_manifest.py`, on a project that it configures). In a tree
  configured before a merge, `--component-set` had left out every new test without a word
  (24 of 42 ran), and tests whose `build-target:` labels were new failed on programs that
  nobody had built. `list` and `list --tests` then read the CMake files instead of the old
  list. `check.py gate` always regenerated first. (The Linux lead, 2026-12-24, after
  "ninja: error: unknown target 'acpi_example'"; the PC lead the same day; tools batch 12.)

## C. check.py gate and lint

- [x] **C79.** `check.py gate`'s estimate gives a total only when most of its steps have a
  recorded time, and else names those without: it had said 34 s for a gate of 4 min 45 s.
  (From the self-review of tools batch 14, 2026-12-25; tools batch 15.)
- [x] **C78.** `check.py gate NAME --only early` runs `precheck`'s checks and the
  standalone step of the named components in one call, for each component's commit; the
  standalone step is left out where a whole gate leaves it out, and a check that fails
  does not hide what the standalone step says. Two of three faults that a batch's closing
  gate found would have shown so. (From the 12m memory-and-the-core self-review,
  2026-12-25.)
- [x] **C21.** `check.py gate` ends with every failed step and test and its first failure,
  on its last line: a worker read the last lines of a dhcp gate, missed a failed
  `dhcp_cost_runs`, and ran the gate three times. (12g udpsrc, 2026-12-24; with N167,
  2026-12-28.)
- [x] **A62.** `mutate.py --unproven` lists the entries, over all specs (17 s) or
  `--spec`'s, that have no verdict at the current code, without running them: those whose
  last verdict was no pass first, then those without a run, then those that passed at
  other code, from the record of runs (E30) (2026-12-27: 18,291 of 18,407, since the
  record on the PC is 7 hours old; none of them a survivor). Another machine's runs do not
  count. Its last line begins with the count to act on, last verdicts that were no pass,
  and gives the record's age beside the total. To run some of them is E30's
  `tools/ci.sh sample 5m --mutations-only`, which covers every entry. It takes what is
  worth most for its seconds, so over the whole tree its picks were nearly all cheap
  entries of `tools/tests/`; `--under libraries` or `--under hal` reaches the others.
  Nothing is missing for finding bad entries; what it finds is no rate for all of them.
  Two entries of `rp2350` proved nothing, one a survivor and one that hung, and no
  selection showed that they had not run since they were moved. (From the bus-defects
  self-review, 2026-12-24.)
- [x] **C61.** `check.py lint --fix` runs `usage.py sync` for the example files that it
  reformats (tools batch 27, 2026-12-28). `tools/lint/rewrap.py` keeps a README's field
  lines (`Untrusted input:`, `Footprint gate:`) apart since `212604520`, and may break a
  hazard's title: `check_release.py` compares it without its line breaks since
  `d465e0594`. (From the 12m coro-gheap and core-defects self-review and the 12m storage
  series', 2026-12-24.)
- [x] **C60.** `check.py lint` takes a file by its absolute path, and fails for one
  outside of the checkout, a directory and a name that is not there; it ignored them and
  printed `[ok]`. (From the tools batch 12 self-review, 2026-12-24; landed with N158,
  `1b50ad040`, and tried again on 2026-12-28.)
- [x] **C73.** `check.py gate` names the branch's mutation entries that have no verdict
  (`tools/mutate/unproven.py`), with the command that runs them: 16 entries were called
  proven in a README before they had run. (From the 12m net-service self-review,
  2026-12-24, as I61 and N63; tools batch 15, 2026-12-26.)
- [x] **C72.** `check.py gate NAME` runs every test of the component, or names each that
  it left out with the reason, and its verdict counts them. A component's tests are
  `tools/own_tests.py`'s: those that its directory adds, scripts and checks that something
  does not compile among them, and those of the root with its name. On linux-gcc 268 tests
  of 38 components were in no gate; `website` ran two of four and no page test (N93, N82).
  Wasm is a gate's preset for what only it has; tests that only an image's preset has are
  named with the command. (From the theme and WebAssembly self-review, 2026-12-24; tools
  batch 15, 2026-12-26.)
- [x] **C71.** `check.py test NAME` with an unknown name suggests the nearest tests, the
  one that runs an example of that name first, also in a list and for several presets.
  (From the 12l net-low self-review, 2026-12-24, as N99; tools batch 15, 2026-12-26.)
- [x] **C69.** `check.py gate` runs the checks of seconds (`boards.py check`,
  `check_deps`, `usage.py check`, the release check) before clang-tidy, the builds and the
  tool tests of `deps`, and stops there, also with `-k`; the changed examples run
  carelessly before the tests, and with `--only early`. Two gates of minutes ended on such
  a check. (From the firmware-guides self-review, 2026-12-24; that a gate says how far
  origin/main is ahead landed with tools batch 15; the rest with batch 27, 2026-12-28.)
- [x] **C67.** `check.py gate NAME` names the tests outside the component that use it
  (`tests/`, `examples/`, `platforms/`), as "not run", for every preset that has them:
  four and how many more, with the command that prints the others
  (`tools/header_users.py`; tools batch 27, 2026-12-28). `dns-failures` changed what a
  repeated lookup gives; its gate passed, and `iocp_layers_test` in `tests/windows/`
  failed at the merge. (The PC lead, 2026-12-24.)
- [x] **C66.** `check.py gate NAME` ends with "not passed on windows-clang at this code"
  and the command when the component has tests there (`gate_checks.windows_note`). The
  gate tests on linux-gcc, linux-clang and linux-asan; one that passed whole hid that
  `json`, `nmea` and `wide` gave Windows another answer for `__int128`. (From the
  math-defects self-review, 2026-12-24; that it is true after a pass, N106.)
- [x] **C62.** No step of a gate passes with nothing checked and no word of it. The
  release step of a Windows component read linux-gcc's manifest, which has none, and said
  ok: `check_release.py --only NAME` now finds a component that another preset has and
  fails a name that none has. A gate whose `--only` steps do not apply fails (`--only
  release` of an application had passed), a step a component does not have gets a `[skip]`
  line in `gate` and `precheck`, the standalone tests fail when they select none, and a
  Windows component's standalone step says that it built the library alone. Also read from
  linux-gcc alone until now: the dependency rules (`check_deps.py`, which had never seen
  `hal/windows/`; no error in them), the case counts of Windows tests, and `usage.py
  refresh`. What stays: E62, G60, G61. (12l's pilot of batch 13b, 2026-12-24.)
- [x] **C0.** A gate runs the `interop-runner` label (40 Docker cases, serial, 921 s on
  linux-gcc) on linux-gcc only, and only when the QUIC path changed since the merge base
  (`libraries/net/quic`, `libraries/net/http3`, `tools/interop`, the qns program): a gate
  over quic spent about 2200 s on it across gcc, clang and asan, which add no evidence
  about the peers. Also `check.py gate --slowest N`. (2026-12-23; `tools/gate_reach.py`.)
  (From the M5 dashboard-gaps self-review, 2026-12-23.)
- [x] **C1.** A gate's standalone step builds and tests the component's own targets only,
  counting the programs of the required components it leaves out (2026-12-23; on the PC
  at load 3 to 5, cold: http 105 s to 23 s, http3 172 s to 19 s). It runs whenever a file
  of the component changed (its tests run unoptimized nowhere else: crypto's secret on
  the stack, 5da495b41, which the old skip let through), a CMake file of a component it
  requires, `cmake/`, or a tool its build runs. Why the skip of 77c28a4f0 did not apply:
  http's tests do require netstack and uring, so their CMake files are part of its
  configure; and a checkout whose `main` was old counted what it had merged from origin
  (`tools/merge_base.py` now takes the later merge base). (From the accept-loop batch
  self-review, 2026-12-22; also 13j tls_stream, 2026-12-14: 207 s; M5 native TLS
  record-adapter, 2026-12-19: 599 targets cold, 302.3 s plus 37.4 s of tests, warm
  2.1/34.9 s; adjacent receive, 2026-12-20: HTTP 520 cold steps, 360 compiles and 160
  links, 280.6 s plus 31.7 s, warm 0.1/19.9 s; parser experiments, 2026-12-20: HTTP2/QUIC
  320.6/335.5 s plus 33.8/55.1 s; selected source waits, 2026-12-21: async component-all
  275/277/275 steps on GCC/Clang/ASan, 49.7/85.4/119.3 s, standalone 119.3/10.0 s;
  selected exchange sources, 2026-12-21: async/uring/simulation standalone
  118.6/124.9/119.7 s plus 10.1/14.7/10.3 s, the combined gate 737.79 s. These are
  observed steps, not cold compile counts.)
- [x] **C2.** `check.py precheck COMPONENT`, in about a minute, before a gate: the release
  checks (README fields, names, counts, test file names), lint without clang-tidy,
  clang-tidy's compile-command coverage of each changed .cpp, the 32-bit link probe, and
  the document checks of `ci.sh deps` (2026-12-23; 16 s for coro and charconv, trees
  built, PC at load 3). (From the HTTP/3 batch self-review, 2026-12-22: three gates of the
  batch failed only at release; also 13j E8 boundary, 2026-12-14; 12g every-version,
  2026-12-15; 12g names and async frames, 2026-12-15.)
- [x] **C3.** `check.py gate --changed`: the components the branch changed, and only the
  steps its changed files reach, each one left out named with its reason (2026-12-23;
  `tools/gate_reach.py`). It is for an open batch; a finished item needs `gate NAME`.
  (From the 13j E8 sweep self-review, 2026-12-14: 20 gates ran for 4 real library changes,
  about 94 minutes; also hello-web directions, 2026-12-15.)
- Under "C19. The source checks and the size rule read what follows a function with a requires-clause":
  - [x] The body after `void f() requires X` was taken for an initializer that runs to the
    next `;`, so later members were lost, and a `private:` with them; a
    requires-expression's or a concept's body counted as a function's. Now 499
    declarations stand where 233 wrong ones did, in the whole tree. Two ratchet entries
    went (`pipelined_client::request` is private; `e1000/nic.hpp` has 326 of its 678 lines
    in bodies), and 13 findings in code already on main were recorded.
- [x] **C77.** The release check's `freestanding` names a component that has only headers and
  that no freestanding probe or board example includes, directly or through other headers
  (`tools/check-release/probe_checks.py`): `stability` had never compiled for 32 bits. It
  reads includes, so a template that a probe includes and never instantiates passes. (The
  Windows PC's tools batch 12, 2026-12-25; from the 12m time-readings self-review.)
- [x] **C75.** `check.py gate` prints an estimate first, from its steps' last times in this
  checkout, and says when it is over 20 minutes. It then runs what `precheck` runs, the
  32-bit link probes among it, and stops there when that fails. It leaves out the tests and
  the standalone build of a component when they passed on the same files: those that ninja
  and ctest say they were built from, every CMake file, the tools and the compilers, by
  content (`tools/gate_record.py`; `--again` runs them, CI always does). A gate of seven
  components took 22 min 36 s, of a limit of 20, and two batches lost ten minutes each to a
  fault that the probe finds in one. (The Windows PC's tools batch 12, 2026-12-25, as the
  next three; from the drive-for-exfat, network-socket and machine self-reviews.)
- [x] **C76.** `check.py test` and `gate` mark each test of a minute or more, on every preset:
  `audio_meter_loudness_test` took 115.7 s on linux-aarch64 and nothing said so. (From the
  12m audio self-review, part three, 2026-12-24.)
- [x] **C65.** `check.py gate`'s last line tells a run whose only failures are skips from one
  with a real failure, and the skips known on this machine (`tools/known_skips.json`) from
  the others. It still fails. (From the exfat-defects self-review, 2026-12-24.)
- [x] **C74.** `check.py gate`'s last line names the files that its formatter changed: it said
  "all steps passed" and left one uncommitted. (From the 12m drivers-one-call self-review,
  2026-12-24.)
- [x] **C8.** A gate does not run `ci.sh deps` again when it passed on these same files,
  and a `[skip]` line says when (`tools/ci/deps_passed.py`: file contents and modes, what
  git knows, where main is, the configured build trees, at most a day, never under CI). By
  content, not by HEAD: a commit in between keeps the pass, an uncommitted edit ends it.
  `--only deps` runs it. (The Windows PC's tools batch 11, 2026-12-23; from the
  accept-loop batch self-review, 2026-12-22.)
- [x] **C9.** `check.py gate` tests a component that has no test on its usual presets on
  those that have one, as the CMake files say, and a line says so: `rpi-3b` and
  `rpi-zero-2w` on qemu-aarch64-kernel, `storage-demo` on kvm-x86_64 and qemu-aarch64, the
  eight components of `hal/windows/` on windows-clang. The registry names no platform.
  (The same batch; from the workers' self-reviews, 2026-12-13, 13h's C7 worker.)
- [x] **C6.** A gate stops when lint or `ci.sh deps` fails and at the first configure or
  build that fails, names the steps that did `NOT RUN`, and ends with `FAILED at ...` and
  status 1; `-k` (`--keep-going`) runs every step whatever fails, and a failed test or
  release check stops nothing. A release check whose preset cannot be configured now
  fails: it was left out, and the gate could pass. (The Windows PC's tools batch 10,
  2026-12-23; `tools/gate_progress.py`. From the L1/L3 batch self-review, 2026-12-22: a
  lint-only failure came after 34 minutes of tests; also 13j E2/E3, 2026-12-13.)
- [x] **C4.** A gate reports as it goes: a `[run]` line as each step starts, the failed
  tests by name before the excerpt, each preset's build and test time, and its five
  slowest steps. (The same batch. From the accept-loop batch self-review, 2026-12-22;
  also 12g https shared-pool and NTP loose-ends, 2026-12-16; prepared heads, 2026-12-15.)
- [x] **C18.** A command that `tools/check.py` stops at its time limit (`run`) leaves none
  of its children alive: landed with B25. (From the refusals, stage logs and fuzz
  campaign self-review, 2026-12-23.)
- [x] **C17.** The gate code is `tools/gate.py`, a pure move out of `tools/check.py`, whose
  options and output stay. (The Windows PC's tools batch 6, 2026-12-23; from the
  mutate-lock tools self-review, 2026-12-15.)
- [x] `check.py gate NAME[,NAME..]` runs lint, `ci.sh deps` and the link probe once
  (413030ef4, `GateSeveral` in `tools/tests/test_check_targets.py`); it answers the
  IGMPv3 self-review's `check.py gates A,B,C` (2026-12-16) and 12g (i4)'s "one tidy and
  one deps pass" (2026-12-17).
- [x] `gate_binary` excludes `.dtb` files (5f1f13731).
- [x] `check.py gate` runs `ci.sh deps` first and stops on its failure (2026-12-14).
- [x] `check.py gate NAME --only STEP` (77c28a4f0); it answers the 12d web coroutine
  handlers self-review's standalone build of one component (2026-12-14) and 12g (i2)'s
  `check.py standalone NAME` (2026-12-16): `gate NAME --only standalone`.
- [x] The standalone step skipped when no CMake file it reads changed (77c28a4f0).
- [x] A gate of several components ends with a line per component naming its failed
  steps (b02d447b8).
- [x] `check.py gate` builds the targets its selected tests declare in `build-target:`
  labels (a5083fac3; asked by the 12g https shared-pool self-review, 2026-12-16).
- [x] `check.py lint` runs `mutate.py --check-spec` on the specs a change touches
  (2026-12-14).
- [x] `check.py lint --changed [REV]` (b02d447b8); it answers the 13j Block devices
  self-review (2026-12-14), the 12d web router self-review's `lint --component` for
  committed files (2026-12-14) and 12g (a) JSON's `lint --since REV` (2026-12-15).
- [x] `check.py lint --fix` refills long `//` comments before clang-format, and lint
  names the rewrap command beside a long comment line (2026-12-15).
- [x] `check.py lint --changed` checks changed Python files (`tools/lint/py_lint.py`,
  2026-12-15).
- [x] **C20.** `check.py precheck NAME` runs `tools/boards.py check` when the branch changed
  a file that the pages are made from: a change to such a component left the generated page
  stale until the gate's deps step. (Tools batch 25, 2026-12-27, with C80 and C81.)
- [x] **C80.** `check.py precheck NAME` also runs clang-tidy on the `.cpp` files of NAME
  that the branch changed, the newest first and no more than fit in 20 s; the others, and
  those that a changed header would add, are named with the command. It only looked whether
  they had a compile command: capturing coroutine lambdas in a test were told at the closing
  gate, over an hour after they were written. (From the self-review of a chip on a wire,
  2026-12-27.)
- [x] **C81.** `check.py precheck NAME` also runs the `*_frames` tests of NAME, on linux-gcc
  and linux-clang, whose program is built or at most six build steps from it; the others are
  named. A new coroutine in `usb::sockets` had no budget: that was told by the closing gate,
  over three hours after its commit, and the gate had to run again. (From the self-review of
  a Pi in a screenful, 2026-12-27.)
  - [x] What takes seconds of a gate is in `precheck`, and it names every other step that the
    change needs with its command, and what it had nothing to look at for.
- [x] **C82.** `tools/frames/frames.py list --image PRESET TARGET` tells the frames of an
  image: what has a coroutine is compiled again with `-g` beside the preset's build, and
  what the linker kept is listed. `pico2_cooler` took 8 s (its largest: 368 bytes), and
  `hello_web` on kvm-x86_64 104 s with 2 jobs. The code of `pico2_cooler` was the same
  with `-g`; only the paths in its strings were longer. A worker compiled its object again
  by hand several times. (From the self-review of a Pico 2 in one object, 2026-12-27;
  tools batch 26, 2026-12-28.)

## D. footprint.py and image sizes

- [x] **D30.** A program with a patch applied (a feature disabled, a function moved) is
  compared with the unpatched build: `footprint.py diff --symbols --patch FILE` (E67), not
  a script of its own, whose base, presets and output would be the same (2026-12-27).
  (From the 12g dashboard self-review, 2026-12-24.)
- [x] **D1.** `footprint.py diff` builds a base once and reuses it: its files are kept in
  `build/bases/` per revision, compilers, preset and target, for the three revisions used
  last, and several targets and presets go in one call (`TARGET,TARGET -p PRESET,PRESET`),
  one base build a preset, with a sections line for each at the end (2026-12-23;
  `build_at.cached`; on the PC at load 2, hello_minimal and hello_web on kvm-x86_64 and
  qemu-aarch64: 53 s the first time, 9 s the second, with a warm ccache). (From the
  one-tls-server self-review, 2026-12-22: six serial diffs, about 4 minutes each; also
  accept-loop batch, 2026-12-22; network-headers split, 2026-12-14; 12g event-log,
  2026-12-15; web router gaps, 2026-12-15; charconv callers, 2026-12-15; tools batch 5,
  2026-12-15: 13j T6 ran four diffs by hand for a brief's "both architectures"; the 12g
  LOG-3 self-review, 2026-12-16: an AArch64 cost not skipped; 12g /now JSON, 2026-12-16:
  each diff rebuilt main's base, about 40 min over two rounds of cuts; 12g (d) paged pool,
  2026-12-16; 12g (i1) stack tables, 2026-12-16; the host HTTPS handshake's L2, L4 and
  dashboard self-reviews, 2026-12-21: six runs rebuilt one base; 12g T1 race-child,
  2026-12-21: the worker wrote its own scripts; 11b app buffer waits, 2026-12-21.)
- [x] **D2.** `footprint.py diff` and `insn.py --base-rev` default to the merge base with
  main, and say when a named base is not an ancestor or is older than the merge base (a
  diff against a moved main counts main's own changes as the branch's) (2026-12-23;
  `tools/merge_base.py`). (From the HTTP/3 batch self-review, 2026-12-22; also 12g names
  and async frames, 2026-12-15, as `diff-main TARGET`; tools batch 5, 2026-12-15: a diff
  showed only main's drift; 12g IPv6 coverage and mDNS address-line, 2026-12-16; 12g (h),
  2026-12-17.)
- [x] **D20.** `footprint.py diff` removes its temporary base worktree when stopped, and
  the next run one that was killed (2026-12-23, with D1: `tools/build_at.py`). (From the
  JSON loose-ends self-review, 2026-12-16: a PAUSE left `/tmp/footprint-base-*` registered
  as a worktree.)
- [x] **D21.** `footprint.py diff` says whether each side was rebuilt: a base is `built` or
  `kept`, and the build here says its steps or `up to date` (2026-12-23, with D1). (From
  the web-json review fixes self-review, 2026-12-15.)
- [x] **D13, D28.** `footprint.py diff --symbols --match REGEX`, over two saved binaries
  or a TARGET and its base, totals and lists only the names REGEX finds, template
  arguments included. (The Windows PC's tools batch 11, 2026-12-23; from the accept-loop
  batch self-review, 2026-12-22, where `--top N` hid the multishot symbols; also 12g (e)
  TCP leases, 2026-12-17; 12k AES-GCM and Huffman, 2026-12-23.)
- [x] **D3.** A grown function read without hand work: `footprint.py diff --symbols
  --disasm REGEX` prints, for each function of the two builds that differs, its calls,
  what is inlined in it with bytes and places, and the instructions' diff with what only
  moved masked; the raw listings are kept in `build/disasm/`; an unaffected consumer is
  another TARGET. (The Windows PC's tools batch 10, 2026-12-23;
  `tools/footprint/disasm_diff.py`. `full_client::handle`, 310 to 807 bytes between
  4ebc309fd and 8e7a2554a: 323 of them are `engine::interval`, newly inlined, 248 of
  those the loops of `exp2_seconds`. Data that has no symbol is not told from other such
  data, and a `movw`/`movt` address that only moved shows. Filed with no source named: the
  ready line's +114 bytes were read by hand; also native TCP close, 2026-12-20; 12g T1
  boundary-chain, 2026-12-21; the host HTTPS handshake's L4 self-review, 2026-12-22.)
- [x] `footprint.py check --max-text [REGEX=]BYTES` (`tools/tests/test_footprint.py`).
- [x] `footprint.py diff A B --symbols [--top N] [--ignore REGEX] [--same]`
  (e9a05ac89); names demangled, which answers the web minimal-API research
  self-review's "a symbol-size tool that demangles GCC's names" (2026-12-13), and `--top
  N` the prepared heads self-review's request (2026-12-15).
- [x] `footprint.py diff --symbols --base REV TARGET` (d9857ad4c); it is the 12d web
  router fixes self-review's image-size delta tool against a base ref (2026-12-14).
- [x] `footprint.py diff --workdir` creates the directory, and every `diff --symbols`
  prints a `sections:` line before and after (d8fe48a4a); it answers the 12d
  HTTPS-on-host self-review's before-and-after size tables (2026-12-14) and the 13j T4
  self-review's text, data and bss of both builds (2026-12-14).
- [x] `diff --symbols` hides zero-size renames unless `--all` (774dab7fe); it is the 12g
  event-log wiring self-review's `--nonzero` (2026-12-15).
- [x] `footprint.py probe BINARY REGEX...` (a37419b53); it answers the 12g cost recovery
  self-review's `footprint.py sizes ELF REGEX` (2026-12-17).
- [x] `footprint.py` counts RISC-V's `amo*`, `lr` and `sc` as atomics, and
  `gheap_page_footprint` is registered on every preset without a sanitizer, qemu-riscv32
  included (dd995f653; asked by the Windows PC's 13g and 13i self-reviews, 2026-12-22).

## E. ci.sh, tiers and the deps stage

- Under "E30. Tests chosen by their history (the owner, 2026-12-26; their words in plan/rules.md, "Tests chosen by their history")":
  - [x] **The record:** `tools/ci/history/` (`store.py`, `record.py`, `snapshot.py`), one
    SQLite store (WAL) in `<git common dir>/vtr-history/history.db` for the checkout and
    its worktrees. It records from `check.py test` (no FILTER runs), run.py's
    `stage_preset` (its JUnit, stopped and unstarted tests as not run) and `run.py ctest`
    (ctest's lines), and from mutate.py's `verdicts.Book` with the entry's key and its
    proof's digest. Mutate's oracles run with `VTR_HISTORY=0`. A broken or locked store
    is warned about once and skipped (`tools/tests/test_history.py`). Measured on the
    recording functions: 16 to 19 ms per `check.py test` call whose build and tests take
    0.3 s or more (the snapshot's git commands run in a thread meanwhile), 72 ms when
    nothing comes between; 101 to 104 ms for a stage of 2,509 JUnit cases.
  - [x] **The fingerprint** (`fingerprint.py`, `graph.py`, `pydeps.py`): from git blob
    ids of the source inputs, computed later from each run's snapshot at the tree's
    current input sets. A compiled test takes its targets' edges in build.ninja, the
    headers ninja recorded, the commands' text (flags, defines) and its component's
    tests/. A script takes its imports. A target never built takes its component's
    include/ and is marked coarse. The misses are in the module's docstring: the compiler
    and system files, run-time libraries, QEMU and its firmware, the environment, files
    named at run time, and a CMake change that alters no edge. 2,509 linux-gcc tests
    and 17,173 entries took 3.9 s with the closures cached (22 s before its two slow
    loops were fixed).
  - [x] **Decision, not the owner's:** a mutation result's fingerprint is this tool's,
    which can be computed for every entry at once (about 4 s). mutate's proven.py digest
    is kept beside it in `proven`. That digest takes minutes over all entries (ninja three
    times per oracle), and for a "cmd" entry it covers every file of the checkout, so it
    differs at every commit. The alternative, comparing proven digests, would leave every
    "cmd" entry always unrun.
  - [x] **The import** (`importer.py`): the JUnit files, `build-test` logs, verdict files,
    proven.json and tools/mutate/history.json of every worktree, each file once.
    times.json is read where it is, as prices. A trial into a scratch store read 18,463
    results from 294 files.
  - [x] **Statistics** (`history.py stats`), and **the sample** (`ci.sh sample`;
    `score.py`, `sampler.py`, `pack.py`). The sample prices each pick with cost.py and
    dependents.predict. Mutation entries run through mutate.py, one run per spec, and it
    stops at the budget by SIGTERM, then SIGKILL.
  - [x] **No starvation under churn** (the intent review, through the lead): a pending
    item's priority grows by 120 an hour of its wait, counted from its last run at any
    fingerprint or its first record (the store's `seen` table), so an item whose inputs
    change before every sample keeps its clock. A sample takes the longest-waiting item
    whenever it fits the whole budget and more in waiting order up to a fifth; a tenth
    goes to items passed at their code, longest unrun first (what the fingerprint misses:
    the compiler, flags, firmware); the rest by priority. `stats` counts samples by
    running the sampler on a simulated clock (at most `--samples`, 300 by default) and
    gives the longest wait (`tools/tests/test_history_sampler.py`).
  - [x] **The real sample:** `ci.sh sample 5m --preset linux-gcc --seed 42` in a worktree
    with no linux-gcc tree picked 117 of 18,752 items, predicted 285 s: one test in the
    waited part (aarch64_bench_smoke, 180 s predicted, 302.9 h waiting), 6 tests and 110
    entries by priority, none settled (nothing was at its code). All 117 ran and passed
    or were killed (one expected survivor) in 81 s of the 300; the store holds 117 rows
    from it, each with its snapshot.
  - [x] **Wiring into the tiers** (the Linux lead, 2026-12-27): outside them. The lead
    runs `tools/ci.sh sample 5m` after each merge whose outer tier passed, while no
    build-heavy worker runs, and `sample 20m` when the machine is otherwise idle
    (`merge-worker`, section 3). The alternative, a sample filling outer's leftover
    budget, would make every outer run take its whole 20 minutes and change what outer
    guarantees. At 5 minutes a sample, rotation through the corpus is about 74 days (the
    E30 self-review); the price ratio above and the idle 20-minute samples are what
    shorten it.
- [x] **E19.** The last line's `standalone` stage builds each library's `vtr_<name>`
  target. Since 9165c5bd0 (2026-12-12) `stage_standalone` in `tools/ci/run.py` had looked
  for a ninja target named `crypto:`, but the library's target is `vtr_crypto:`, so it took
  each of the 128 components for a header-only one and stopped after its configure. The
  next last-line run stands for M4 and M5. (Read and checked with `ninja -t targets all`
  for crypto, tls, http and uring in tools batch 4, 2026-12-23. Fixed in 11bfe48a1,
  2026-12-23; `tools/tests/test_ci_run_stages.py`, `tools/tests/test_package_test.py`,
  `tools/tests/ci_run_mutations.json`.)
  - [x] **The fix:** `vtr_` and the name with `-` as `_` (`target_name`, as
    `vtr_target_name` does), in the search and in the build. The fingerprint carries a
    version tag (`STANDALONE_VERSION`), so the components "passed" so far are built once
    again.
- Under "E19. The last line's standalone stage builds each library's vtr_<name> target":
  - [x] **A stage that built nothing fails,** per library and by name rather than by a
    count: a library whose configured tree compiles an object of its own `src/`, or whose
    `src/` holds sources its `CMakeLists.txt` never makes header-only, fails when it has
    no `vtr_<name>` target ("crypto has sources to compile (src/aes.cpp) and its
    configured tree has no target vtr_crypto"); so does a tree `ninja -t targets` cannot
    list. The manifest was left as it is: `src/` and the configured tree tell the 30
    compiled libraries from unwind, aarch64, cortex_m and riscv, which compile only in an
    image. The other stages: `stage_fuzz` fails with no `*_fuzz` program, with a `.corpus`
    file (written by `vtr_fuzz` at configure) whose binary the build did not make, and on
    a seed corpus that is not a directory; `stage_format` and `stage_tidy` fail when `git
    ls-files` lists nothing; `packages` with no released library, a name that is none
    (G21) or a library with no public header. `stage_preset` already refused an empty
    selection.
    - [x] The `interop-runner` stage fails when none of its cases ran (all skipped, as
      with no Docker image), saying why; some skipped and the rest passed still passes,
      listing the skips (`stage_preset`'s `must_run`; `tools/tests/test_ci_run_select.py`,
      `Interop`; four entries in `tools/tests/ci_run_mutations.json`, killed). Decided by
      the lead under the owner's "go autonomously" (2026-12-23).
- Under "E2. What ci.sh deps leaves out for a change of documents alone":
  - [x] When every file changed since origin/main is a document (`*.md`), it leaves out
    the configure with the four checks that read linux-gcc, and the tool tests that read
    no document, each on a `[skip]` line with its reason (`tools/ci/deps_reach.py`).
    Everything runs for any other file, a mutation spec included, when git cannot tell,
    when nothing changed, in a CI run, and with `ci.sh deps --full`. The list of the
    tests that read documents is checked by every full run (`tools/ci/unit_tests.py`
    records what each test opens). The checks that read the sources alone run before the
    configure. (The Windows PC's tools batch 6, 2026-12-23.)
- [x] **E9.** ASan in the tiers: `ci.sh inner NAME` also runs the component's tests under
  linux-asan (`fat_test` takes 8 s there), and the outer tier runs linux-asan (265 s of
  ctest wall time at `-O1`) when its prebuild keeps that tree built, or records why not.
  (From the F6/F10 self-review, 2026-12-13: a heap overflow in `fat` went unseen because
  no tier anyone runs included ASan.) Closed without the change (the lead, 2026-12-24):
  ASan stays in `check.py gate NAME`, which runs a component's tests on linux-asan and
  would have caught the `fat` overflow, and in the last line (its `linux-asan` stage,
  the libraries' own tests: E28). Not in outer: the owner's 2026-12-23 direction puts
  every compiler but linux-gcc in the last line ("running every compiler feels like
  something that belongs in the longest possible test runtime"). Not in inner: a cold
  asan build of a component and its dependencies can alone exceed inner's 300 s, and
  linux-asan is the last line's largest unmeasured cost. The alternative was an inner
  asan run when that tree is already built.
- [x] **E10.** The outer and last-line tiers' preset stages (`stage_preset`) run a
  QEMU test that timed out beside the others again alone, as `run.py ctest` does, when
  every failure of the run is such a timeout: one that passes alone is recorded as
  passed and named in the stage's line ("load timeout, passed alone: NAME (N s)"), one
  the deadline stops alone is left for the next run, one that fails alone fails
  (2026-12-24; `labelled` and `run_alone` in `tools/ci/run.py`; the `QemuTimeouts` cases
  of `tools/tests/test_ci_run_select.py`, 5; `tools/tests/ci_run_mutations.json`, 12,
  all killed). (From the 13j Packet devices self-review, 2026-12-14.)
- [x] **E67.**
  `footprint.py diff --symbols --patch FILE [--base REV] TARGET[,TARGET] -p PRESET[,PRESET]`
  measures what a patch costs in an image, in a scratch copy, for a change that is only
  being tried: the base is kept, so the next patch is one build (2026-12-27; hello_web on
  kvm-x86_64: 21 s). `--head REV` and `--base-patch` stay D4's. (From the `net-low-apis`
  self-review, 2026-12-24. Its wish for a comparison of two benchmark builds exists:
  `tools/bench/collect.py --ab`.)
- [x] **E68.** A driver of an example puts it on a TUN or TAP device in `unshare -rn` and
  runs a command of Linux against it: `tools/netns/example_net.py`, with `ping` for
  `ip_ping`, `curl` for `tcp_web`, `ip neigh` for `ethernet_who_has` and `nc` for
  `udp_report` (2026-12-25). `dns-linux`'s drivers keep `small_network.py`: they need no
  device, and what they share with it is one call. (From the same self-review.)
- [x] **E69.** `usage.py sync` and `check` refuse a guide's marker without a fence right
  below it, whose block was silently absent, and an example's `// guide:` line with more
  than a name, which the formatter makes by joining it with the comment after it. (From
  the driver guides' self-review, 2026-12-24.)
- [x] **E74.** `check.py test A,B` runs the names that it knows and fails at the end for
  the others; for a program that has a test `NAME_runs`, the message says so.
- [x] **E71.** `check.py precheck` takes the `compiler-contract:` label of a test that has to
  fail to compile, as the outer tier's tidy does (`contract_sources` in
  `tools/gate_checks.py`).
  (The Windows PC's tools batch 12, 2026-12-25; from the theme library's report and the arena
  self-review, 2026-12-24.)
- [x] **E75.** `mutate.py --spec` runs the other entries when one cannot be written or does
  not build, and exits 1 (`--keep-going` is still accepted and changes nothing).
  `--check-spec` fails with `[UNREAD]` when it cannot read the tests of a preset that an
  entry needs. (The Windows PC's tools batch 12, 2026-12-25; from two batches and the 12m
  network-socket self-review.)
- [x] **E60.** `tools/commit_checks.py` runs the test files under `tools/tests/` that
  import or name a changed tool (`tools/ci/unit_tests.py --of FILE...`), beside its other
  checks: 8ed073262 changed the arguments of `tools/mutate/contain.py`, and
  `test_mutate_held.py`, which starts it by hand, failed until the next commit. A test
  that reaches the tool through another one runs only in `ci.sh deps`. (The Windows PC's
  tools batch 11, 2026-12-23; from its batch 10 self-review.)
- [x] **E20.** Three tool tests that failed under load (12, a `ci.sh deps` of 1,487 s) no
  longer time a stand-in oracle by the wall clock: `test_mutate_proven`'s cases of the
  ten-minute limit run on a clock that only the oracles move, and in `test_mutate_contain`
  an oracle's limit is over once it has started its processes. All 34 tests of the two
  files pass on 2 cores beside 12 busy loops. (The lead, 2026-12-23.)
- [x] **E22.** `run.py ctest` does not run a test whose program is
  older than its build, lists it as `[INCOMPLETE]` and fails: after `cmake --build ... --
  -k 0` failed for two programs of windows-clang, the tests of both passed with the
  programs of an earlier build. One `ninja -n` answers for a tree that is up to date
  (`tools/ci/stale.py`); `check.py test` and `build -k` asked already. (The Windows
  worker, 2026-12-23.)
- [x] **E21.** `tools/commit_checks.py`: the six checks before a
  commit at the same time, with one exit status, only those that read a changed file.
  Typed one after the other, with their output cut by `tail`, a failure was missed twice.
  E13, which also runs a component's gates, stays open. (The Windows PC's tools batch 6
  self-review, 2026-12-23.)
- [x] **E23.** (E20 in its commits.) The tool tests of `ci.sh deps` run several
  files at a time, each in a process of its own, at most 8 and no more than the cores to
  use: 131 s before, 18 s now (8 at a time), 35 s on 4 cores, 69 s on 2 (the PC, load 1
  to 3). What they share was found by running each file alone under inotify watches of the checkout, `build/`,
  `/tmp`, `~/.cache` and `.git`, with every lock, bound port and kill recorded: no file
  writes to the checkout or to a path of another. Two suites side by side on 4 cores then
  found two faults of the tests themselves, repaired: `test_wait.py` matched the sleeps of
  another run, and a stop in `test_build_at.py` needs SIGINT, which a shell's background
  job ignores. And the check of `DOCUMENT_TESTS` no longer fails on a tree with an
  uncommitted document: mutate.py's own tests ran in the checkout, whose every edited file
  it hashes, and now run in a repository of their own (`tools/tests/mutate_tree.py`). (The
  Windows PC's tools batch 7, 2026-12-23.)
- [x] **E17.** test_ci_sh's `DepsLogs` cases run `ci.sh` in a repository of their own. In
  the checkout, a CMake file newer than `build/linux-gcc/vtr-manifest.json` (a merge) put
  the reconfigure note in the fixture's log and failed two of them; with a file made
  newer, the old cases failed 2 of 20 and the new ones pass. (2026-12-23;
  `tools/tests/test_ci_sh.py`.) (The lead, merging `tools`, 2026-12-23.)
- [x] **E18.** test_screenshots_dashboard's case of a log stream that ends does not depend
  on the load. The stand-in ended `/log` 0.2 s after its lines; a page seen with every
  panel filled inside that gap passed the first wait, drove its traffic and waited the
  second one's 20 s. `/stability` is now answered only once the browser has asked for
  `/log` again, so no look can find the page filled; with the gap made 1 s the old case
  failed at once. Its browser cases ran through E4's relay on the PC. (2026-12-23;
  `tools/tests/test_screenshots_dashboard.py`, `screenshots_mutations.json` there.) (The
  lead, merging `tools`, 2026-12-23.)
- [x] **E28 (F-outer; E21 in its commits).** One run of a tier is its budget, and outer
  runs one compiler (the
  owner, 2026-12-23: `plan/rules.md`, "A budget is the run's length"). Before, on main
  after header-wide merges, the old outer (format, deps, compliance, linux-gcc,
  linux-clang, tidy, linux-tsan, linux-fma, kvm-x86_64) took five runs: linux-gcc build
  449 s and tests 211 s, linux-clang 811 s and 452 s, tidy 573 s and 413 s, linux-tsan
  609 s still building, linux-fma and kvm-x86_64 never started (the lead's numbers).
  Landed in `tools/ci/run.py`:
  - [x] Outer is format, regenerate, deps, compliance, `linux-gcc-changed` and
    `tidy-changed`; linux-gcc's whole tree and tests, linux-clang, linux-tsan, linux-fma,
    kvm-x86_64 and the full tidy are the last line's, which keeps every stage (`Tiers` in
    `tools/tests/test_ci_run_select.py`).
  - [x] `linux-gcc-changed` runs the linux-gcc tests defined under the components changed
    since its last completed run (else the merge base with main; a file maps to the
    deepest manifest component holding it, else its nearest directory with a
    `CMakeLists.txt`), and builds only the targets those tests name; not the dependents
    (decided by the lead under the owner's "the different libraries should be
    independently testable to a high degree", 2026-12-23). Tree-wide files select every
    test: the root `CMakeLists.txt` and `CMakePresets.json`, `cmake/` (test registration
    and labels, toolchains, `registry.json`) and `tools/ci/` (the selection itself).
    Documents alone (`*.md`, `plan/`, `design/`, `research/`, `bug-reports/`,
    `showcases/`) build nothing, nor does a file in no CMake directory (a tool's script,
    whose tests deps runs). It shares linux-gcc's test ledger, so the last line reruns
    only what outer did not pass (`ChangeDirs` and `Changed` in
    `tools/tests/test_ci_run_select.py`).
  - [x] One cold outer run passes after a header change, measured under `lock.py`
    (`CCACHE_DISABLE=1`, linux-gcc's objects removed with `ninja -t clean`, the last
    completed base at HEAD):
    - `failure.hpp` (core): 203 s of 1,200 s, lock load 0.75 at the start and 1.00 at
      the end. Format 18 s (every file: no counting format ledger yet), regenerate 3 s,
      deps 163 s, compliance 3 s, linux-gcc-changed 6 s (6 tests of
      `libraries/core/core`, 16 build steps), tidy-changed 10 s. Deps failed in that run
      on a test fake of the changed `test_units` signature, since fixed.
    - `http2/connection.hpp`: 229 s of 1,200 s, every stage passed, lock load 0.53 at
      the start and 4.77 at the end. Format 0 s, regenerate 3 s, deps 169 s, compliance
      3 s, linux-gcc-changed 43 s (26 tests of `libraries/net/http2`, 111 build steps),
      tidy-changed 12 s.
  - [x] A stage builds what its selection runs: every preset but linux-gcc and
    linux-clang builds the targets its selected tests' `build-target:` labels name, and a
    selected test naming none fails the stage. On main's trees: linux-tsan 64 of 2,121
    build steps, linux-fma 32 of 1,835, kvm-x86_64 369 of 372. The web app's hand-written
    twin tests (`m1_sim_props`, 163 tests) gained their labels; a fresh tree listed them
    as naming nothing. linux-gcc's tests need 2,196 of its 2,199 steps, so it builds the
    whole tree.
  - [x] Tidy: outer's `tidy-changed` analyzes the library and hal sources changed since
    the last completed tidy and one source per changed header (from linux-gcc's recorded
    dependencies), instead of every source that includes it (about a thousand after a
    `failure.hpp` change). The full tidy analyzes 1,191 compile commands for 954 database
    sources: 237 are configuration variants (different macros: different code, so kept),
    26 identical commands (2 %, left), and the headers' share is parse work that
    `HeaderFilterRegex` does not reduce.
  - [x] `-fno-var-tracking` was measured and not kept: one compile alone, quiet (load
    1.0), 26.6 s to 20.4 s for `connection_test.cpp`, 15.3 s to 12.2 s for
    `web_serve_test.cpp`; but it costs every developer's debugger at `-Og`, and the
    change-scoped outer tier fits without it, so the linux-gcc preset keeps `-Og -g`.
    `-O0` would save 13 % more but made the test run nearly four times longer (F6,
    2026-12-13: 619 s against 167 s).
  - [x] A run that stops at the budget fails ("the tier FAILED: over its 1200 s budget",
    exit 3); each ledger entry names its run, and an entry counts only for that run or
    once it completed inside the budget (`build/ci-state/runs.json`), so a later run
    redoes the stopped run's work; a run past the tier's own budget under a larger
    `--budget` (the GitHub jobs', which now name `last-line` for the stages outer no
    longer holds) finishes and is recorded as over budget; `status` prints the last run
    against the budget and the over-budget runs' total since the last completed one
    (`OverBudget` in `tools/tests/test_ci_run.py`). Entries written before this record
    count as not done: the first runs after the merge redo everything.
  - [x] Every preset stage and `regenerate` configure from the preset each run (seconds),
    so a flag a preset gains reaches an existing tree.
  - [x] **A cold outer run after a tree-wide change ends inside its budget:** it is the
    dependents stage's (below), every component a dependent in manifest order, so it
    stops at what fits instead of at the budget. Before, a change to `cmake/`,
    `tools/ci/` or the root CMake files tested every component, so linux-gcc built and
    tested the whole tree: measured with the whole tree in outer (load 0.94 when the lock
    admitted it, 13.50 at the end; `CCACHE_DISABLE=1`, a comment added to `failure.hpp`,
    `-fno-var-tracking`), linux-gcc's build was at step 2,122 of 2,199 when the budget
    stopped it (1,156 s); its tests alone: 1,312 in 246 s (user 885 s, sys 120 s; load
    2.34 to 5.76). With `-Og -g` the cold build alone took 1,589 s. The build and the
    tests are both CPU-bound on this machine's four cores (eight threads), so running
    them side by side (item 4) gains nothing and was not built. What would: CMake's unity
    build, whose first probe failed on file-local names defined twice (charconv, http,
    web, x509, http3, hyperv, the netstack test variants, the hello-web twins,
    `m1_sim_https`); targets of several sources hold 38 % of the compile time. Or a
    narrower tree-wide list (a `cmake/` file only some components include).
  - Top translation units on linux-gcc, cold at eight jobs beside the rest (edge seconds,
    four to five times their time alone): `tls_connection_option_test` and
    `tls_connection_test` (`connection_test.cpp`, 134 and 128), `hello_web_memory` (118),
    `hello_web_sim` and `hello_web` (`hello.cpp`, 104 and 97), `fmath_test` (94), the
    hello-web hyperv twin's `twin_https.cpp` and `twin_h3.cpp` (85 and 83), `http_test`
    (79), `quic_tls_test` (77). None is out of line with its siblings by more than its
    variants: no single file's fix is a real gain.
- Under "E28 (F-outer; E21 in its commits)":
  - [x] **Outer fills its remaining budget with dependents** (decided by the lead,
    2026-12-23, from the merge's intent review; 2026-12-24, `tools/ci/dependents.py`,
    `tools/ci/cost.py`, `stage_dependents` in `tools/ci/run.py`;
    `tools/tests/test_ci_dependents.py`, 24 cases;
    `tools/tests/ci_dependents_mutations.json`, 29, all killed). A stage of its own,
    `linux-gcc-dependents`, last in outer: once the changed components' own tests have
    passed at this tree, the tests of their dependents, grouped by the component (else the
    application directory) that defined them, nearest first by the manifest's reverse
    dependencies, then the applications whose build commands name a changed component or a
    dependent; in rounds, each the groups predicted to fit in what is left (build steps
    `ninja -n` would run, priced from `.ninja_log` by ninja's own command hash, ccache
    hits and unseen compiles at the tree's mean real compile; tests at ctest's
    `CTestCostData.txt` means; a shared step counted once; times 1.5, plus 15 s a round),
    a group that does not fit passed over for a later smaller one, each round's build and
    tests stopped 10 s before the deadline. The tier's verdict names the dependents not
    reached ("not reached in the budget, for the last line: N dependents (...)"); the
    stage's base advances at every run that fails nothing, so what one run did not reach
    is the last line's, never a backlog for the next outer run (the lead, 2026-12-24,
    after the intent review). After a tree-wide change `linux-gcc-changed` runs nothing
    and every component is a dependent, in manifest order (every dependency first).
    Evidence before: a cold `failure.hpp` change passed outer in 203 s having compiled 16
    build steps and no caller. Planned on main's linux-gcc tree with every build step cold
    (read only): a `core` change has 135 dependent groups, of which 41 (361 tests:
    allocators to web) fit in the 990 s an outer run leaves after the 203 s above; the
    planning took 9 s.
    - Decided here: a stage of its own after `tidy-changed`, not inside
      `linux-gcc-changed` as the item had it, so that the dependents cannot starve the
      tidy of what changed; the alternative reserved tidy's predicted time inside one
      stage. A group passed over does not end the choice (the item's "stops at a
      boundary"): a later, smaller dependent may still fit, and every one passed over is
      named. Dependents are found by the manifest graph, not by which tests' objects
      include the changed file: on a warm tree a dependent the change does not reach has
      nothing to build and its tests are current, so it costs nothing; on a cold tree
      nothing tells them apart.
    - [x] Fixed: a tree-wide change passed outer having run no test (the lead, on main at
      4412a2da7, 2026-12-24). linux-gcc-changed's base was its last completed run's, and
      from there a tree-wide file changed, so it deferred every test to the dependents.
      The dependents had no base of their own and fell back to HEAD's first parent,
      from which the change was not tree-wide; they then waited on own tests that
      linux-gcc-changed never ran, and "not started" counted as a pass. Now
      linux-gcc-changed records the base it took its change from, and the dependents'
      change also holds what changed since that base (`Change`'s `also`), so a deferred
      tree-wide change is tree-wide there too. The dependents fail, not pass, when the
      change's own tests have not passed, or when no test of a tree-wide change fit.
      The exact sequence is a case of `tools/tests/test_ci_dependents.py`, with 5 more;
      `tools/tests/ci_dependents_mutations.json`, 9, all killed.
  - [x] **Outer's deps runs the tool tests a change reaches** (2026-12-24;
    `tools/ci/unit_tests.py --affected`, `tools/ci/opened/sitecustomize.py`; the
    `Affected` cases of `tools/tests/test_deps_reach.py`, 7, and `test_ci_sh.py`;
    `tools/tests/deps_reach_mutations.json`, 24 more, all killed). Each full run records
    what each test file read (files opened, a module's source for its bytecode, the
    directories it listed, and whether it started a program that may read the checkout
    unseen); `--affected` runs the files whose record a change since origin/main reaches.
    Every file runs in a CI run, for a change under `tools/ci/`, with no origin/main, in
    the last line (its new `deps-full` stage) and with `ci.sh deps --full`. Each test file
    now runs in an empty directory of its own, so a program it starts without a directory
    reads nothing of the checkout by chance: 25 of 120 files (124 of 338 CPU-s) are still
    unseen readers and always run (git 10, python3 7, sh 5, ninja 2, g++-14 1). From the
    record of a full run here: a change of `failure.hpp` runs 27 files (127 CPU-s, the
    longest 32.6 s), of `tools/check.py` 44 (178 CPU-s), of `cmake/vtr.cmake` 27 (133).
    The 163 s was not reproduced: on a quiet machine the whole deps took about 80 s (the
    checks before the configure 27 s, of them `mutate.py --check-spec` 15 s; the tool
    tests 35 to 50 s at 8 at a time; the configure 8 s); each part now ends with a
    `[time] deps:` line, so the next slow run says which part it was. Decided here:
    selection by recorded reads, not a list kept by hand beside `DOCUMENT_TESTS` (a
    list goes stale silently; a record is redone by every full run); a wall-clock gain
    of a few seconds on a quiet machine, a third of the CPU under load.
- Under "The last line is one cold run inside 3,600 s with every compiler and preset present (the lead, 2026-12-24: not several runs, which would be the multi-hour testing the owner removed)":
  - [x] fuzz builds its 74 fuzz targets alone, not the tree: −711 s (1,484 of 7,179
    CPU-s); each target's seconds are its share of 180 s at 8 at a time (20 s today,
    at most 74 × 20 / 8 = 185 s; a tree with more targets gives each less, never under
    5 s) (2026-12-24; `fuzz_targets`, `fuzz_seconds` and `stage_build(named=)` in
    `tools/ci/run.py`; `tools/tests/test_ci_run_stages.py`, `test_ci_run_select.py`;
    `tools/tests/ci_run_mutations.json`, 12, all killed).
  - [x] **Only linux-gcc builds and tests the whole tree; every other preset tests what
    differs there and builds only that** (the lead, 2026-12-24, after the intent
    review, from the owner's 2026-12-23 "the different libraries should be
    independently testable to a high degree that e2e integration tests across a half
    dozen compilers isn't needed"; `LAST_SCOPE`, `scoped` and `preset_stage` in
    `tools/ci/run.py`; the `LastScope` cases of `tools/tests/test_ci_run_select.py`, 6;
    `tools/tests/ci_run_mutations.json`, 16, all killed). linux-clang, linux-asan,
    linux-tsan and linux-fma run the tests the libraries and hal define for themselves,
    not their examples, benchmarks' smoke runs, footprint images, twins or interop runs
    (`OWN_DROPPED`); linux-aarch64 those of the components whose code differs by
    architecture (`ARCH_DIRS`: an intrinsic, an atomic, a byte order, the unwinder, the
    barrier, the devices' rings) and the numeric ones; each image its `qemu`-labelled
    tests. No CMake label was needed: the selection is by the directory whose
    `CMakeLists.txt` defined the test, as outer's own selection is, and by the labels
    the tests already carry. Building only what the whole selections ran saved nothing
    (linux-clang's 848 targets were 2,215 of its 2,218 build steps); these scopes do.
  - [x] The full tidy analyzes each source once, from its first compile command
    (`one_variant_db` in `tools/ci/run.py`; `tools/tests/test_ci_tidy.py`; 3 mutations,
    killed): clang-tidy analyzes a source once per command its database holds, 237 of
    1,191 were repeats, about −200 s. It reverses this item's earlier choice to tidy
    every variant; outer's `tidy-changed` still does.
  - [x] **The cut that keeps every compiler and preset present** (the lead, 2026-12-24,
    from Claude's proposal; the alternatives it was chosen over: linux-clang folded
    into linux-asan, both clang-20, saving about 1,930 s but losing the `-O2` build; or
    linux-gcc's whole tree cut to its own scope too, saving about 900 s of build, but
    then the examples and twins compile on no compiler in the last line). linux-gcc
    builds and tests the whole tree first; every stage after it has a weight
    (`LAST_SHARES` in `tools/ci/run.py`: asan 300, clang 200, tidy 200, each image 60,
    linux-aarch64 100, tsan and fma 30 each, fuzz 60, each tree stage 20), and a
    preset's share is the time left times its weight over the weights of the stages
    still to run (`share`, over `AHEAD`, which the tier sets before each stage), so
    what a stage leaves unused goes to those after it. In its share a preset takes its
    scope's tests by owner, nearest the dependency root first (the manifest's order,
    then the applications), in rounds of what `tools/ci/dependents.py`'s `choose`
    predicts to fit, as `linux-gcc-dependents` does (`stage_shared`); a round's work
    ends 10 s before the share does. When nothing fits at its first round, its
    cheapest group runs, inside the tier's deadline, so each preset runs something.
    The verdict names per preset the groups it did not reach ("not reached in their
    shares: linux-asan 3 (...)"); they are not a backlog and the stage passes. What
    the shares leave out is the libraries' own tests on that preset, which the gates
    run per component (`check.py gate`: linux-gcc, linux-clang, linux-asan). The
    `Share` cases of `tools/tests/test_ci_dependents.py` (13; a two-stage last line
    under `main()`); `tools/tests/ci_dependents_mutations.json`, 24 entries for them,
    23 killed and one equivalent kept as `"expect": "survives"`.
    - [x] Two fixes from M5's first real last line (2026-12-28; `ctest_jobs`,
      `physical_cores` and `stage_shared` in `tools/ci/run.py`; `TestJobs` in
      `tools/tests/test_ci_labels.py`). ctest runs one job per physical core
      (`ctest_jobs`; 4 here, where 8 at once timed out `fat_torn_test` and
      `kept_power_test`, 35 and 41 s alone and 77 and 85 CPU-s at load 12, and
      `fat_exfat_format_test`, `gpsdo_days_runs` and `website_make_test`). And on
      linux-clang the compiler-contract tests go first, in a round of their own: `tidy`
      fails until they are passed on the linux-clang ledger
      (`tidy_contracts.ast_sources`), which a share that ends before the scope does
      cannot be relied on to reach. The round runs only the tests that compile sources
      outside the compile database (`tidy_contracts.required`; 236 here, not the 272
      labelled: 36 labelled `theme_refused` tests compile a source the database has),
      and only on linux-clang. `Share` cases
      `test_linux_clang_runs_its_compiler_contract_tests_first_in_a_round_of_their_own`
      and `test_other_presets_do_not_take_a_contract_round`; 3 mutations, killed.
    - [x] Three fixes from the first full last line (2026-12-28 05:16, 3585 s of 3600,
      failed: tidy, linux-aarch64; deps-full 430 s, linux-gcc 1198 s with 2655 of 2655
      passed at 4 jobs, linux-clang's 283 s share). The contract round of that run
      forced whole groups first (552 tests, 238 s) and cut 4; now it is as above. (1)
      `tidy` failed before any unit: 7 sources outside the compile database had owners
      without the `compiler-contract:` label (28 tests: `random_dropped`,
      `random_predictable`, `crypto_dropped`, `crypto_predictable`,
      `x509_crypto_dropped`, `x509_crypto_refused`, `random_linux_dropped`); their
      CMakeLists set it (`hal/linux/random-linux`, `libraries/core/random`,
      `libraries/security/crypto`, `libraries/security/x509-crypto`). (2)
      linux-aarch64's `throw_trace_needs_capture` linked the preset's aarch64 archive
      with the host target: its probe command takes
      `--target=${CMAKE_CXX_COMPILER_TARGET}` when set
      (`libraries/core/throw-trace/CMakeLists.txt`). (3) `throw_trace_print_test`'s
      handler case saw QEMU user mode's own abort message after the handler's line under
      the emulated preset: the harness now drops that line (below), and the case checks
      the handler's line is the last the program wrote.
    - [x] Three fixes from the second full last line (2026-12-28 06:35, 3585 s of 3600,
      failed: kvm-x86_64-1core, linux-aarch64, standalone; tidy passed: 462 units, 236
      compiler contract tests current; linux-clang 297 s, 74 of 157 groups in 2 rounds;
      linux-gcc 1165 s, 2655 of 2655; linux-asan 441 s, 38 groups). (1)
      `console_stall_qemu` on kvm-x86_64-1core under 4 concurrent tests pushed the pipe
      full only as its 2 s fill budget ran out, so the waiting write was the last and
      nothing came after it; the harness's pause is 8 s and the fill gets 4 s
      (`--pause-seconds 8` in the four boards' tests, `console_stall_demo.cpp`). (2)
      `core_test`'s exact panic-line checks failed on linux-aarch64: QEMU user mode
      prints `qemu: uncaught target signal 6 (Aborted) - core dumped` on an emulated
      process's stderr when it aborts (its core dumper reports success when the
      process's limits forbid a core); `child_posix.cpp` drops that line from a captured
      aborted child's text, tested by `testing_child_test` (4 mutations, killed). (3)
      standalone: a configure killed at its share deadline left a cache whose
      `CMakeCXXCompiler.cmake` listed no compile features, and the next run's configure
      trusted it: 6 components (`topology-linux`, `machine`, `regs`, `devicetree`,
      `hatproto`, `oscillator`) failed; `stage_standalone`'s `work` removes the build
      directory when a configure fails or is stopped.
- Under "The cut that keeps every compiler and preset present (the lead, 2026-12-24, from Claude's proposal; the alternatives it was chosen over: linux-clang folded into linux-asan, both clang-20, saving about 1,930 s but losing the -O2 build; or linux-gcc's whole tree cut to its own scope too, saving about 900 s of build, but then the examples and twins compile on no compiler in the last line)":
  - [x] Tidy, fuzz and the tree stages run on their shares too (the lead,
    2026-12-24): `under_share` in `tools/ci/run.py` gives each of them (tidy,
    boot-netns, release, packages, standalone, fuzz, interop-runner) the deadline of
    its share, ending 10 s early, and one its share stopped passes and names what it
    did not reach, rather than leaving the tier unfinished. The full tidy and
    standalone take their units nearest the dependency root first (`owners_by_root`:
    the manifest's order) and name the owners of the units not reached
    (`shared_pool`, `not_reached`: "tidy 30 (libraries/net/http, ...)"); fuzz gives
    its targets what is left of its share once they have built, over the rounds of
    JOBS targets (`fuzz_seconds`; `FUZZ_WALL` only outside a tier's run); a tree
    stage its share stops is named as not finished.
    `tools/tests/test_ci_run_stages.py` (`Shares`, 4, and a fuzz case),
    `tools/tests/test_ci_tidy.py` (1);
    `tools/tests/ci_run_mutations.json`, 23 new, all killed, and 6 rewritten.
- Under "The last line is one cold run inside 3,600 s with every compiler and preset present (the lead, 2026-12-24: not several runs, which would be the multi-hour testing the owner removed)":
  - [x] `fmath_test` takes 552 s under qemu-user (linux-aarch64), a test over a
    minute: it bounds that stage; a smaller size there would take it to the stage's
    next longest, `gpsdo_test` (372 s), then `sync_rings_test_3` (261 s). Filed as
    phase 13h's F14, for a build-slot batch (2026-12-24).
- [x] `tools/cmake_tests.py` takes a toolchain that sets `CMAKE_SYSTEM_NAME` as
  cross-compiling, as CMake does: a freshly configured linux-aarch64 tree failed `ci.sh
  deps` with 44 host-only tests counted (c9b4af913, 2026-12-23).
- [x] **E1.** `tools/ci/run.py` and `tools/ci.sh` print their usage for `--help` in any
  position and refuse, with exit 2 and before any stage, an option, mode or extra argument
  they do not know. So do two forms nobody had filed: `run.py nightly` ran the last line,
  and `outer --only TYPO` said every stage had passed. `source_lint.py` and
  `size_check.py` refuse an unknown option instead of counting it as a file, and
  `source_lint.py --prune` whatever follows it. (2026-12-23; `tools/tests/test_ci_run.py`,
  `test_ci_sh.py` and `test_source_lint.py` there, with `tools/tests/ci_run_mutations.json`,
  `ci_sh_mutations.json` and `source_lint_mutations.json`.) (From the Tidy reporting
  self-review, 2026-12-19; also upkeep's help probes, 2026-12-19; 2026-12-21: `--help` ran
  the full outer tier for 1201 s.)
- [x] **E3.** A failed `ci.sh` stage names the unit tests that failed (`failed tests:`, the
  line before its log's path, so a gate's and a tier's excerpts show it), and each run
  writes a log of its own: a failed one stays in `build/ci-logs/runs/` whatever runs
  beside it or after it, and `build/ci-logs/deps.log` is still the last run's.
  (2026-12-23; `tools/tests/test_ci_sh.py`, `tools/tests/ci_sh_mutations.json`.) (From the
  Windows PC's 13g and 13i self-reviews, 2026-12-22.)
- [x] **E4.** The two `ci.sh deps` tool tests that failed under load no longer depend on
  how fast the machine is. test_tcp_control's stand-in collector exited 1 when SIGINT
  arrived inside its first `print` (the handler printed too, a reentrant write); it now
  takes the signal with `sigwait`, and a new case makes the kernel raise SIGINT inside
  that write every time. test_screenshots_dashboard judged a page 2 s after its load,
  whatever had arrived; it now judges once the page is at rest, and a slow page is a case
  of its own that needs no browser. (2026-12-23; `tools/tests/test_tcp_control.py`,
  `tools/tests/test_screenshots_dashboard.py`, with
  `tools/tests/tcp_control_mutations.json` and `screenshots_mutations.json` there.) (Filed
  twice on 2026-12-22: load 7.5, a 338 s deps run; and under a worker's build load.)
- [x] **E5.** Every tier ends with one line that names the failed stages and those left at
  the deadline (`inner`: its steps, on every way out), and a stage that passes gives its
  log's full path; `--only` says that the selected stages passed, not the tier.
  (2026-12-23; `tools/tests/test_ci_run.py`, `tools/tests/ci_run_mutations.json`.) (From
  the workers' self-reviews, 2026-12-13; also validation-batch upkeep, 2026-12-19.)
- [x] `ci.sh deps` notices a linux-gcc manifest older than the CMake files or
  `cmake/registry.json` and configures again (80 s once, then 8 s).
- [x] `ci.sh build-test` runs `run.py ctest`, which fails on an empty selection
  (2026-12-13).
- [x] `ci.sh deps` checks the compliance citations (`compliance.py cases`), runs
  `decisions.py check`, and refuses `-fno-exceptions` or `-fno-rtti` outside `cmake/`
  (2026-12-14 and 2026-12-15).
- [x] `ci.sh build-test --keep-going` (7116d9b08), and a QEMU test that timed out
  rerun alone and reported as a load timeout when it passes (2026-12-14).
- [x] `ci.sh` with no arguments prints its usage and exits 2 (2026-12-15).

## F. plan.py, indexes.py, decisions.py and adhoc.py

- [x] **F1.** `decisions.py renumber RECORD NEW [--write]` moves a record, its heading,
  its citations and the index in under a second, a dry run by default, and lists the bare
  numbers it leaves; when main has another record of that number, only the citations the
  branch added. `decisions.py reserve [COUNT]` takes the next numbers that no branch's
  record and no other session has (a ref `refs/decisions/NNNN`, seen by the worktrees of
  one clone, not by another machine). (2026-12-23; `tools/renumber_decision.py`,
  `tools/tests/test_renumber_decision.py`, `tools/tests/renumber_decision_mutations.json`.
  From the one-tls-server self-review, 2026-12-22: by hand, about 15 edits over 20 files;
  also the workers' self-reviews, 2026-12-13: the timer heap's 0092 to 0093 took about
  110 edits.)
- [x] `tools/plan.py left`, `write` and `check` (the owner, 2026-12-14;
  `tools/tests/test_plan.py`); the 13b stub closed and the "Not started" rows rewritten.
- [x] `plan.py find` and `plan.py move` (2026-12-15, `tools/plan/move.py`).
- [x] `tools/indexes.py diff REV` (2026-12-15).
- [x] `tools/indexes.py open DIR` lists a review that is a directory (its `README.md`)
  instead of crashing, and refuses a name that is no report in one line, exit 1
  (2026-12-23; `tools/tests/test_indexes.py`, `tools/tests/indexes_mutations.json`; asked
  by the Windows PC's lead).
- [x] `plan.py resolve`, and staging an unmerged `PLAN.md` with no markers
  (2026-12-15).

## G. Docs, release and source checks

- [x] **G60.** `ci.sh release` checks the Windows components too: 12l's batch 13b fixed what
  six of the eight failed, and `chosen` in `tools/check-release/check_release.py` takes
  every preset's components in a whole run. (C62, 2026-12-24.)
- [x] **G74.** `source_lint.py --prune` refuses while sources are untracked: it dropped
  entries that were still needed. So does `size_check.py --prune`, which had the same
  fault; with `--paths`, for the sources there. (From the 12m time self-review,
  2026-12-24.)
- [x] **G73.** `rewrap.py` leaves alone a Markdown line that begins with `Untrusted input:`,
  `Footprint gate:`, `Compliance matrices` or `Versions follow`; `Status:`, `Names:` and
  `Usage guide unchanged:` begin a paragraph. It reads and checks every file before it writes
  one, and refuses a line number beside `--fix`. (The Windows PC's tools batch 12,
  2026-12-25; from the 12m dns-windows, kept-and-drive and time-readings self-reviews.)
- [x] **G21.** `tools/release/package_test.py NAME` refuses a name that is no released
  library with exit 2, and `--help` prints its usage; before, either deleted
  `build/packages`' installed prefix, checked nothing and printed "packages: all 0
  installed and consumed" with exit 0. (Read in its `main` while doing E1, 2026-12-23.
  Fixed with E19, 2026-12-23; `tools/tests/test_package_test.py`.)
- [x] **G1.** The tools under `tools/` that start with `#!` are executable (43 files were
  mode 100644, `tools/perf/insn.py`, `tools/lint/py_lint.py`, `tools/lint/move_entries.py`
  and `tools/lint/split_header.py` among them), and `py_lint.py` refuses a changed one that
  is not (2026-12-23; `tools/tests/test_py_lint.py`, `tools/tests/py_lint_mutations.json`).
  (From tools batch 5, 2026-12-15; also console cut, 2026-12-18; 12g (g), 2026-12-17;
  upkeep-after-HTTP, 2026-12-21.)
- [x] `check_release.py` reads every preset's test names from its CMake files
  (`tools/cmake_tests.py`) and reports an unreadable preset as unchecked.
- [x] `check_release.py` checks each README "(N cases)" (the `case-counts` scan,
  2026-12-14).
- [x] `tools/lint/ratchet_diff.py` and `source_lint.py --record FILE...`; and
  `tools/lint/backlog.py` counts every ratcheted backlog (7e342825f).
- [x] `size_check.py --prune --paths P...` (2026-12-14).
- [x] `tools/lint/move_entries.py --from OLD --to NEW [NEW...]` (5fda31a02, 7e342825f);
  it answers the workers' self-reviews' "a file rename moves its entries in all three
  ratchet files" (2026-12-13) and the network-headers split's several `--to` files
  (2026-12-14).
- [x] `registry.py`'s `namespace_of` drops a testing header's namespace only when another
  component owns it (2026-12-14).
- [x] `tools/lint/rewrap.py FILE LINE`, `--check`, `--fix` (b0392471a);
  `--selftest-tree` (776cc6f4d) and `--selftest-tree --changed` in `ci.sh deps`
  (f521308d9).
- [x] **G23.** `rewrap.py --check FILE` reports the paragraphs that the working tree
  changed and counts the others, which `--whole` lists: a worker editing a shared file
  tells its own lines from others'. (From the second PC lessons self-review, 2026-12-24.)
- [x] **G28.** `commit_checks.py` checks only the mutation specs that a change may have made
  stale, in 0.3 s (N68); a change of documents alone checks none. (12l usage6, 2026-12-25.)
- [x] **G29.** `rewrap.py --fix` touches only paragraphs the working tree changed, and
  `--fix --whole` refuses a file under `plan/`: on a whole file it had rewrapped other
  sessions' paragraphs, 1,760 lines of 12m's file among them. (12l usage6, 2026-12-25.)
- [x] **G75.** `usage.py check`, which `commit_checks.py` runs, also tells of each guide
  what `check_release.py` finds in its shape and its grade: a first section that does not
  open with a whole example, a gap that the README does not state (0.3 s for all 166). The
  commits of two guides passed it, and the gate's release step refused both. (From the
  self-review of a Pi in a screenful, 2026-12-27.)
  - [x] It names a guide where no preset builds a component, which nothing read, and says how
    many guides it read, not "ok" of none.

## H. Perf, bench and the lock

- [x] **H62.** `insn.py` has a time limit, five minutes unless `--limit` says otherwise,
  and prints each benchmark as it is counted. At the limit it stops valgrind and names the
  case it was in, with a smaller `--iterations` or an `--exact` as the way on. Without a
  filter, `json_bench` ran 72 minutes and printed nothing: one case parses 64 KB, 10,000
  times. (From the 12l usage-formats self-review, 2026-12-24; tools batch 22, 2026-12-27.)
- [x] **H64.** `insn.py --image ELF` counts the instructions of a Cortex-M or RV32 image
  under QEMU by function, with the `hotblocks` plugin of QEMU's build directory: 5 s for
  `cm_gpsdo_second`, 3.2 billion instructions. `qemu_run.py --icount` makes the guest's
  clock count instructions and `--at-most 'REGEX=N'` bounds a number that it prints;
  `cm_gpsdo_second_qemu` bounds a second of each clock about a tenth above what it
  takes. (The Windows PC's tools batch 12, 2026-12-25; from
  the 12m time-costs self-review.)
- [x] **H1.** One benchmark is counted exactly: `insn.py --exact NAME`, and with either
  option the instructions of benchmarks whose names hold NAME are taken off, on both sides
  of `--base` (a base without the benchmark is said). `bench/collect.py --filter TEXT`
  runs only the binaries that have such a benchmark, and refuses one that selects nothing
  before it takes the lock; it named every missing binary already. (2026-12-23. From tools
  batch 5, 2026-12-15: a substring summed two cases into a false 2x regression, and the
  http A/B pairs spent 6 of 8 minutes on cases nobody asked for; also io-prototype step 4,
  2026-12-16: a split case whose name held the whole case's name read as +116%;
  io-prototype step 4 second, 2026-12-16; 11b stream prototype, 2026-12-18; 13j E7,
  2026-12-14; prepared heads, 2026-12-15.)
- [x] **H14.** `bench/collect.py --filter TEXT`: H1. (From the 12k AES-GCM and Huffman
  self-review, 2026-12-23.)
- [x] `tools/perf/insn.py` (00ef9b5c3); it answers the 12d web router self-review's
  callgrind script counting instructions per operation (2026-12-14).
- [x] `bench/collect.py` keys rows by binary and benchmark, alternates runs, and `--ab A
  B` prints both and B/A (b9cbf821f); it answers the 13j E7 elision self-review's
  tools/bench/ab_bins.py (2026-12-14) and the 13j E7 self-review's `--compare`
  (2026-12-14).
- [x] Obsolete: `tools/bench/collect.py --wait` (the 13j E2/E3 self-review, 2026-12-13):
  collect.py has had `--wait` since 9e2ac649f.
- [x] `perf/lock.py status --watch N`, `lock.py wait PID`, a dead holder read as free
  (7102ec8b0), and `watch` deciding on the state it printed (3914d9a50).

## I. Fuzz

- [x] **I62.** `campaign.py` merges its finds into the committed corpus only with `--merge`;
  else they stay in the working corpus, and a line counts them (one run had left 1,409 files
  beside 7). An earlier run's reproducers stay in `previous/`, none in the place of another
  of its name, and a line names them. (The Windows PC's tools batch 12, 2026-12-25; from the
  12m time and kept-and-drive self-reviews.)
- [x] **I1.** `tools/fuzz/campaign.py TARGET` builds only the named targets, and refuses an
  unknown name before it builds. Its merge replaces only the files libFuzzer named, so
  hand-written seeds stay, and only adds to a corpus that several targets share (the four
  TCP targets' merges each dropped what the others need). A first `http3_frame_fuzz` run
  in a worktree with no linux-fuzz tree took 88 s with ccache off, 70 s of it fuzzing (the
  PC, 4 build jobs, load 1.6). (2026-12-23; `tools/tests/test_campaign.py`,
  `tools/tests/campaign_mutations.json`.) (From the HTTP/3 batch self-review, 2026-12-22:
  a 120 s campaign took 28 minutes, nearly all a full linux-fuzz build.)
- [x] **I2.** `tools/fuzz/campaign.py --smoke --seconds S TARGET` is a fuzz run in one
  line: 10 s from the committed seeds alone, the long run when that passed, the merge, and
  a last line with the inputs run and the coverage gained over the committed seeds.
  (2026-12-23; the same tests.) (From the Windows PC's NetVSC, VMBus, heap and shim
  self-reviews, 2026-12-22; also 12d json, 2026-12-15.)
- [x] `tools/testing/src/fuzz_replay.cpp` reports corpus files and edge inputs apart and
  fails on a missing or empty corpus (b02d447b8).

## J. QEMU, netns, lab and interop scripts

- [x] **J1.** `interop_runner.py --sweep`: every case's seconds and the total,
  refusing to start while old runner containers or networks exist. (From the QUIC/HTTP/3
  suites self-review, 2026-12-23.) Done 2026-12-23 with stand-ins for docker and the
  runner.
- [x] **J2.** One runner case list, `tools/interop/qns/runner_cases.txt`, read by CMake,
  `interop_runner.py` and the image's `run_endpoint.sh`. (From the QUIC/HTTP/3 suites
  self-review, 2026-12-23.) Done 2026-12-23; `run_endpoint.sh` ran outside its image,
  its paths moved and its servers stand-ins.
- [x] **J3.** hello-web's QEMU scripts take one `--rtc none:WHY|DATE` option in place of
  `--no-rtc` and `--now-before-lease`. (From the mDNS and IPv6 self-review, 2026-12-23.)
  Done 2026-12-23 (`examples/hello-web/tests/hello_lab.py`).
  - [x] The CMake files pass `--rtc` and the two older names are gone, with the lab
    described in `examples/hello-web/README.md` (the PC's hello-lab-options patch, applied
    by the Linux lead; `hello_web_qemu_no_rtc` and `hello_web_hyperv_dns4_qemu` pass on
    kvm-x86_64).
- [x] **J4.** `hello_linux_test.py --keep` leaves the host running in its namespace and
  prints the commands that repeat one fetch against it. (From the web::h3 batch
  self-review, 2026-12-22.) Done 2026-12-23 (`tools/tests/test_hello_linux_keep.py`; run
  once on the built program with curl and `h3_client.py`).
- [x] **J5.** hello-web's QEMU tests stream their console to a file whose path they print
  first, and keep a passing run's (`--keep-console FILE`). (From tools batch 5,
  2026-12-15: the mDNS conflict work had none to check the ready line against, asked again
  by the ready-line rename work; also console cut, 2026-12-18: two aarch64 timeouts left
  nothing.) Done 2026-12-23.
- [x] **J6.** The hello-web QEMU lab (netns, dnsmasq, chronyd) and its console helpers are
  `examples/hello-web/tests/hello_lab.py`, which the four QEMU scripts and
  `tools/screenshots/` import; the monitor, screendump and "wait for the console to go
  quiet" code is in `qemu_run.py`; `hello_qemu_test.py`'s modes are scenario functions.
  (From the 12g screenshots self-review, 2026-12-15; also 12g event-log, 2026-12-15;
  link-local loose-ends and 12g IPv6 coverage, 2026-12-16.) Done 2026-12-23
  (`tools/tests/test_hello_lab.py`).
- [x] **J7.** `--dns6-late` waits, 15 s at most, for dnsmasq's first RA, and the image is
  judged from there on, not from dnsmasq's start. (From the 12g https shared-pool and NTP
  loose-ends self-reviews, 2026-12-16.) Done 2026-12-23.
- [x] **J61.** The scripts of `examples/` (https, sntp-tool, storage-demo, web-app) and
  `tools/test-runner/qemu_run.py` take their directory from `tools/netns/run_dir.py` too, so
  that a killed run's goes. The two of sntp-tool and the web app's `m1_test.py` and
  `interop_test.py` had left theirs after every run (21 `/tmp/vtr-m1-tls-*` on the PC, 13
  `vtr-sntp-dns-*`), those of https after a run that raised. (From the Windows PC's tools
  batch 11, 2026-12-23; batch 12.)
- [x] **J62.** `usage.py numbers [NAME...]` lists each number with a unit in a `USAGE.md`'s
  text that neither a tested example's output nor the component's README holds, and
  `usage.py check` says how many there are, which is no failure. Sceptical readers had
  found such numbers in five guides (`telemetry`, `random`, `arena`, `gpsdo`, `dns`). (From
  the 12l batch 1 self-review, 2026-12-24; the Windows PC's tools batch 12.)
- [x] **J22.** `tools/tests/test_hello_linux_keep.py`'s stand-in for the host no longer
  loses its SIGTERM. No host ran, and nothing took seconds: the stand-in waited in
  Python's `signal.pause()`, and a signal between the interpreter's last look for one and
  the system call set a flag that nobody read, so it never ended ("kept: no exit 10 s
  after SIGTERM"). On a processor shared with a busy loop 13 of 9,842 were lost; with
  the signal blocked and `sigwait`, 0 of 3,238. A library that holds `pause()` up for 50 ms
  makes the old test fail each time with that message, and the new one pass. (The Windows
  PC's tools batch 11, 2026-12-23; from the Linux lead's merge of batch 9.)
- [x] **J60.** hello-web's network tests and `netns.py`'s servers delete their temporary
  directory when they end, and those that a killed run of the same checkout left
  (`tools/netns/run_dir.py`: a lock held while the process lives). Most were left by runs
  that passed: 173 of the 282 `/tmp/vtr-*` on the PC were `netns.Dnsmasq`'s, which nothing
  deleted. Those of before stay, for they name no owner. (The same batch; from batch 9.)
- [x] `tools/kernel_vm.py (--kernel VMLINUZ | --ci-kernel) [--cpus N] -- CMD`
  (`tools/tests/test_kernel_vm.py`; 2026-12-21).

## K. README image and screenshots

- [x] The root README's hello-web section kept current (the owner, 2026-12-15):
  `readme_image.py sources` in `ci.sh deps`, `measure [--build] [--check]`, the map
  `tools/readme_image_parts.json`, and names placed through the link map.
  - [x] Obsolete: "the README's block is not remeasured here": it has been remeasured
    since (9e220a1b4 among others).
- [x] The appended `.vtrn` name table and the rest of the file as rows (d4629d1d3), the
  headers and alignment row bounded, and `layout` (689aae650).

## L. Sessions, logs and waits

- [x] `tools/tests/test_wait.py` no longer flaky under load (2026-12-14).
- [x] `tools/wait.py` documents its cap, prints the resume command and exits 3
  (fa2b5e7b6; asked by the RP1 SPI and I²C self-review, 2026-12-13).
- [x] Obsolete: "`wait.py --cap` defaults to the timeout" (the workers' self-reviews,
  2026-12-13): the 100 s cap is deliberate, under the Bash tool's 120 s limit, and
  `--cap 0` waits the whole `--timeout`.

## M. CMake helpers, test labels and cmake_tests.py

- [x] **M11.** `cmake_tests.py` sets `CMAKE_CROSSCOMPILING` as CMake does, when the
  toolchain file names the system. Without it the reading of linux-aarch64 had 44 tests
  that ctest does not (`coro_frames`, the ngtcp2 runs), and `ci.sh deps` and every gate
  failed in a worktree where that preset is configured. (2026-12-23;
  `tools/tests/test_cmake_tests.py`, `tools/tests/cmake_tests_mutations.json`.) (From the
  Windows PC's 12k worker, 2026-12-23.)
- [x] `build-target:` labels on the interop and script tests, `build-nothing`, and
  `tools/tests/build_target_labels.py linux-gcc --check` in `ci.sh deps` (bbaeaa933).

## N. Other tools

- Under "N180. Two findings of a worker about the gate (2026-12-28)":
  - [x] The lint step keeps to `CMAKE_BUILD_PARALLEL_LEVEL`: it ran one clang-tidy for
    each processor, 32 here beside a limit of 3. `VTR_TIDY_JOBS` still wins. With a limit
    of 3 a long lint takes longer, and `precheck` reads fewer sources in its 20 s and
    names the others. (Tools batch 28, 2026-12-28.)
  - [x] `check.py warm` says under each preset how many of its build steps were of other
    components, whose, and why. Most of what a worker saw was a fault: ninja's
    `vtr/NAME/all` holds the tests, benchmarks and examples of every component that CMake
    first met below NAME (`vtr/network/all` has `vtr/net-linux/all`), and the first build
    of a gate built them all. It builds the component's own now. (Tools batch 28.)
- [x] **N182.** One command for a finished feature's tests, ten minutes at most, three of
  them mutations (the owner, 2026-12-28; `plan/rules.md`): `tools/check.py done`, with
  what it runs and in which order in the docstring of `tools/done.py`. A fault planted in
  `fat` was found in 5 min 12 s, cold 32-bit builds included. (2026-12-28.)
  - [x] It tries new seeds of the tests of a changed component that search over seeds,
    30 s at most: 600 seeds of one twin found the only fault that needed a run at the
    end, where its own 20 had passed on three compilers. (From the DNS over TLS
    self-review, 2026-12-28.)
  - [x] The runs on a commit that was amended since count for the feature, by the branch's
    name. Those before a rebase onto a newer origin/main do not.
  - [x] `check.py lint` without files, on a clean tree with commits ahead of main, lints
    what the branch changed, and says so. (The same self-review.)
- [x] **N176.** The gate's step `users` runs the lists that are cheap (23 tests, 16 s) and
  prints the others shortest first, each with its price. Its first full runs took 228 s in
  four gates and found nothing; a line of what it had not run named the test that failed
  an hour later, and nobody read it. (N176 to N178: from the self-review of a vault and
  the passwords of users, 2026-12-28.) `tools/users_run.py`: 150 s of likely time for all
  lists together, ended after 240 s. A fault planted in `net-windows` that only
  `web_server_system_test` shows failed the gate, whose last line names the test; the 23
  tests took 26 s there with their build. (Tools batch 28, 2026-12-28.)
- Under "N177. check.py test and the gate say when a test's time on linux-gcc, times what the standalone build takes for others, is over its limit":
  - [x] A `[note]` of both names such tests, with their time and limit
    (`tools/standalone_late.py`; tools batch 28, 2026-12-28). The factor, 5, is measured
    over the 728 tests with recorded times: it names 17 of them, one of the two that ran
    out of their time, and 13 that never took half of it. A test whose own time in a
    standalone build is recorded in a checkout here is judged by that.
- [x] **N175.** `check.py test NAME --stack 256K` runs a test's program with a small
  stack, which shows tasks that nest at `-O0` and `-Og`, and `usage.py output NAME_runs`
  writes the `.out` file of a test by its name, where `usage.py refresh` takes a whole
  component: edits by hand lost a space. (From the self-review of a thousand bad days for
  a drive, 2026-12-28; tools batch 28, 2026-12-28.)
- [x] **N173.** `tools/plant.py precheck COMPONENT`: plants the four faults that
  `.claude/rules/tools.md` asks for one at a time, each with the text that must appear,
  runs `precheck`, puts the files back, and prints `[found]`, `[not found]` or `[wrong
  plant]` when something else failed. Two of four plants by hand were wrong. (From the
  self-review of tools batch 27, 2026-12-28.) On `i2s` it finds the four in 79 s; what a
  component has nothing for is named `[skip]`. (Tools batch 28, 2026-12-28.)
- [x] **N172.** `mutate.py --since origin/main --near-hunks 5 --list` took 105 s, most of
  it for reading the CMake files of 14 presets. (Tools batch 27, 2026-12-28.) It takes
  12 s, and 22 s when a CMake file changed (at a load of 5; tools batch 28, 2026-12-28).
  The CMake files were 11 s of it: `tools/cmake_kept.py` keeps what was read with every
  question that it asked of the machine, and asks them all again before each use. The
  rest was the same answers worked out for each of 1600 entries, and one `git diff` a
  file.
- Under "N170. From the self-review of a secret that a program keeps (2026-12-28)":
  - [x] The gate of a component whose public header changed compiles its users on
    linux-gcc and runs nothing (`tools/header_users.py`, a syntax check of two minutes at
    most, whose time `--price` counts from the number of users): `net-linux` leaked the
    name `vtr::secrets` into each network program, and 820 `.cpp` files say `using
    namespace vtr;`. Those that a new namespace can harm come first. (Tools batch 27,
    2026-12-28.)
  - [x] 41 entries that had been run from a list in the scratchpad counted as "never ran"
    at the gate: a `CMakeLists.txt` was edited while they ran, so no proof was kept, and
    ten later runs pushed the file of their verdicts out. Such a run is kept now, and
    counted in a note (tools batch 27, 2026-12-28).
  - [x] `check.py test NAME -p A,B` runs two presets at a time (`tools/preset_runs.py`;
    tools batch 28, 2026-12-28). They share the jobs of one, so a test with a
    `RESOURCE_LOCK`, or labelled `quiet`, runs alone over both, builds included: a planted
    pair never met in 50 rounds, while ordinary tests did. An edited `fat_torn_test` on
    linux-gcc and linux-clang took 32 s and not 63 (3 jobs, load about 12).
- Under "N169. A check that notices LLVM #230940, where Clang for Windows loses a value on its way out of a try and a destructor may act twice (bug-reports/clang/003-value-lost-between-exception-pads/)":
  - [x] Looked for once by hand, with a pass over the optimized code
    (`find_lost_values.cpp` there): 1244 of windows-clang's 1250 translation units, in 14
    minutes. One function has it, `take_back` in
    `hal/windows/audio-effect-windows/src/install_steps.cpp`: `last_`, the step last
    announced, was lost when a part threw and then `progress` threw too. It keeps nothing
    across a `try` any more, and the pass finds nothing there.
- [x] **N168.** From the self-review of tools batch 26 (2026-12-28; tools batch 27,
  2026-12-28).
  - [x] `commit_checks.py` compiles the mutants of old entries within 5 lines of a changed
    one that no run proved at that code (`mutants_build.py`): one that N165 broke passed
    every check until the closing run. What a changed header breaks in other files stays
    `mutate.py --touched`'s.
  - [x] `mutate.py --near-hunks` says in its last line how many of the entries that it
    left out have no recorded run on this machine.
  - [x] `frames.py list --image` misses a frame that Clang elides into a plain function
    when it inlines the resume part there too: seen with clang-20 on a generator, no
    symbol is left of it. `frames/image.py` and the README say so.
  - [x] C23, A48 and A49 compared with the tools: A48 and A49 are done, C23 but for a
    changed header.
- [x] **N167.** `check.py test` names every failed test in its last line, with its first
  failure; `gate` too (C21). A run piped into `tail` cut the failure off, and a red test
  stood for seven hours. (From the self-review of a Pico 2's sound, 2026-12-28; tools
  batch 27, 2026-12-28: `tools/failures.py`; of more than ten failures the others are
  named without their reason.)
- [x] **N166.** From the self-review of a Pi that loses no scan (2026-12-28).
  - [x] `VTR_SEEDS=301-30000` for `sim::search`: it runs that range, prints the seeds that
    break a rule and the first three stories, and stops at 100 of them or where a repeat
    does not end, with the range that is left. 29,000 evenings of the guide's careful shop
    took 0.24 s in one process. Without it a search reads one variable more. A shell loop
    with a process for each seed did it eight times. (Tools batch 26, 2026-12-28.)
  - [x] `check.py gate --price` counts a preset that is not built in minutes, inside its
    estimate (8 min 55 s to 18 min 44 s were told, 20 min 13 s it took), and proposes no
    part that the gate itself then refuses. `bcm2835,dwc2,usb` on a tree without builds is
    16 min 40 s to 33 min 54 s now, 10 min 28 s of it the builds with their first tests;
    its parts are `dwc2,usb`, and `bcm2835` alone, with `--yes` or after `warm bcm2835`.
    (Tools batch 26, 2026-12-28.)
  - [x] Its number for `tests linux-asan bcm2835` was 2 min 50 s, and it took 5 min 0 s:
    another checkout's first gate after `warm`, 84.8 s, counted as one that built, times
    two. `warm` notes what a build from nothing took, and a first gate after it counts as
    a later one. (Tools batch 26, 2026-12-28.)
- Under "N165. From the self-review of tools batch 25 (2026-12-27)":
  - [x] It checks the usage guides in the process of its release check when that one runs,
    since each read the CMake files of the same ten presets, and what judges the whole
    tree and not the component (boards, decisions, the matrices' cases, indexes) went to a
    second call, `precheck --tree`, which its last lines name. With four faults planted in
    `gpio` (a guide's block, the guides' index, a name of the README, a header that does
    not build for 32 bits) the old and the new one found the same, in 30.3 s and in 22.7
    s, with 109 and 68 s of processor time; the second call takes 8.8 s. All at a load of
    7: at one above 20 it has not run again. (Tools batch 26, 2026-12-28.)
  - [x] What the 18 to 20 s of the release check were: at a load of 4, 5 of 16 s read the
    presets' CMake files, 5 read those of two presets once more for the case counts, 6
    took apart each word of the tree each time that it occurs, and 2 looked through all
    files for each component's sources. It takes 9 s now, with the same names, words and
    sources (compared over the whole tree). (Tools batch 26, 2026-12-28.)
- Under "N164. What tools batch 25 found beside its items (2026-12-27)":
  - [x] Five unused imports went, from `examples/web-app/tests/soak_test.py`,
    `hardware/gpsdo-hat/design/sheet_ocxo.py` and
    `libraries/media/color/tests/reference.py`, which `py_lint.py` reads only when they
    change, and the lines over 100 characters with them. (Tools batch 26, 2026-12-28.)
- Under "N163. From the self-review of a test that finds its seed (2026-12-27)":
  - [x] A `check.py gate` whose tests passed counts the branch's mutation entries that
    were killed at older code alone, and prints the command for exactly these. An entry
    run by a command counts as old after any change of the tree, which the line says.
    (Tools batch 25, 2026-12-27.)
  - [x] `tools/more_seeds.py FILE:LINE --seeds 300` runs a test's loop over seeds in a
    changed copy, each seed in a process of its own, and lists the seeds that fail with
    the first line of each. By hand it took three tries: a loop without braces, a build
    that failed and old programs that ran in its place. It takes 96 of the tree's 99 such
    loops; the other three count in another way. (Tools batch 25, 2026-12-27.)
- [x] **N162.** From the self-review of tools batch 24 (tools batch 25, 2026-12-27).
  - [x] `check.py gate NAME --price` says what the gate would take, and runs nothing.
  - [x] The steps that a gate makes once for all its components are one table,
    `gate_checks.shared_steps`; each was named in some eight places of `cmd_gate`.
- [x] **N160.** What tools batch 24 found silent and left (2026-12-27). Unknown names and
  options given twice were tried on `check.py`, `footprint.py`, `mutate.py`, `merge.py`
  and `usage.py`; these four remained. (Tools batch 25, 2026-12-27.)
  - [x] `footprint.py check BINARY` without a rule is refused (exit 2); it said "ok". No
    test of the twelve build trees at hand passes an empty list.
  - [x] `footprint.py` names a binary that is not there or that nm cannot read, and an nm
    that is not installed, in one line (exit 2); each was a traceback.
  - [x] `mutate.py -p nosuch` is refused, also for an entry with a `cmd`, and a preset that
    no selected entry uses is said to change nothing.
  - [x] `check.py test --plan` refuses the options of a run by name: `--repeat`, `--load`,
    `--before`, `--show`, `--timeout`, `--yes`, `-j` and `-k`.
- [x] **N161.** `py_lint.py` reports an operator with a space on one side only
  (`lines =[`), a comment one space behind code, and a comma without a space in a file that
  has them elsewhere. An Edit whose strings end in a space loses it: six lines of tools
  batch 24 came out so, and no lint looked at spaces. Over all 734 files it found 14 lines,
  each a fault and now repaired, and gave no false alarm. (Self-review of tools batch 24,
  2026-12-27.)
  - [x] A file or a commit that is not there is named, and nothing passes (exit 2).
- [x] **N158.** From the self-review of the kept connections (2026-12-27).
  - [x] `check.py test`, `build` and `gate` refuse a second `-p`, or take both: they ran
    the last one alone and said nothing. A broken test was committed so. Refused, for each
    option with one value, in `check.py`, `footprint.py`, `mutate.py`, `merge.py`,
    `probe.py` and `usage.py` (`tools/once.py`).
  - [x] `footprint.py diff` names an unknown target within a second. This item said that
    it ended with 0, which did not reproduce: it ended with 2, but only after the base was
    built.
  - [x] `--repeat N` counts the different outputs of a test by line.
  - [x] `check.py warm` takes a number of jobs, and leaves out what the gate named does
    not build.
  - [x] A check that no two components define one name in one `detail` namespace:
    `web-client` and `web-server` both had `vtr::web::detail::line`, and no program could
    use both (`tools/lint/detail_names.py`, 2 s, when a public header changed). Of 2485
    such names none is in two components; two pairs of functions share a name and differ
    in their parameters, and are left out. Not seen: overloads with as many parameters of
    other types count as a clash, and names in sources are not looked at.
- [x] **N156.** `check.py list --users NAME` says at its end that it leaves out the tests
  of other libraries, and prints the command that runs them,
  `check.py test --dependents NAME -p PRESET`. It lists compositions alone, by design
  (`tools/component_users.py`), so for `web-client` it named the fridge, and not
  `web-server`'s two tests that have a client in them, which no longer compiled.
  `--dependents web-client --plan` names all seven on linux-clang. (Self-review of the
  kept connections, 2026-12-27.)
- [x] **N157.** `tools/probe.py FILE --cxx clang` compiles FILE with the definitions of
  the libraries that it links, says which, and refuses a `--flags` with another value. It
  had compiled without `VTR_ASYNC_FRAMES`, which the libraries have: a coroutine's frame
  had two layouts in one program, and one with `network-testing` ended with "assertion
  failed: has_value" in `coro/task.hpp`. (Self-review of the kept connections,
  2026-12-27.)
- [x] **N1.** `tools/probe.py` with a target's or preset's flags: `--like TARGET` (it was
  there), `-p PRESET` with the preset's own compiler and options, a cross preset too, and
  `--at DIR` for a changed header or one that no component owns yet. (From the workers'
  self-reviews, 2026-12-13 to 16. Tools batch 21, 2026-12-27, as N2 to N6, N62, N65, N66
  and N127: one tool, whose options go together.)
- [x] **N2.** `tools/probe.py HEADER` compiles a header alone, for each compiler or preset
  named; many at once are `tools/sweep.py --alone H...`, which was there. (From the
  workers' self-reviews, 2026-12-13.)
- [x] **N3.** `tools/probe.py --cxx gcc,clang` and `-p A,B` give every result in one call,
  and each `--flags=` is a variant: compilers by flags. (From the 12f decision-0106
  self-review, 2026-12-14; also web minimal-API research, 2026-12-13.)
- [x] **N4.** `probe.py` finds the libraries by the headers that the program reads, with
  all that they need, and brings them up to date; `--link` is for what no header names.
  (From the core/arena adversarial review's self-review, 2026-12-17.)
- [x] **N5.** `probe.py --functions [REGEX] -p PRESET` (bytes and instructions of each
  function), and private nested types for `--sizeof TYPE`. (From tools batch 5,
  2026-12-15.)
- [x] **N6.** `probe.py --insn` builds and counts in one step, with `tools/bench/include`
  on its include path; a compile that fails leaves no program to count. (From the
  exception-traces research self-review, 2026-12-14; also one-arena design, 2026-12-16.)
- [x] **N60.** `frames.py list --nested --depth N`: "what is this frame made of" needs the
  first level only. (From the fat-defects self-review, 2026-12-24.)
- [x] **N65.** `probe.py` gives a probe with `TEST_CASE`s and no `main()` the test
  runner's. (From the 12m time self-review, 2026-12-24.)
- [x] **N66.** `probe.py --like TARGET` links what that target links: it did when this was
  asked. (From the 12m machine self-review, 2026-12-25.)
- [x] **N62.** `probe.py` names the library that holds an undefined symbol, as `--link`
  wants it. (From the 12m setup-again self-review, 2026-12-24.)
- Under "N136. Choosing and probing by command":
  - [x] `mutate.py --since REV --list` names the reasons for which each entry was selected,
    with the changed file (`because: function, helper (lib/a/tests/a_test.cpp)`), and
    `--reason entry,function,case` selects by them: the rule "those whose code or killing
    test changed" is a command now. Asked for again by the self-review of Contour's loud
    level. (Tools batch 20, 2026-12-27.)
  - [x] `source_lint.py`: a `co_return;` that ends an `if constexpr` block without an
    `else`, in front of another await. Closed without a check, as Clang does not keep a
    frame for each: a coroutine of that form takes 1,120 bytes with the `else` and without
    it, at `-O1`, `-Og`, `-Os` and `-O2` (linux-clang). GCC keeps the locals of the part
    that is never reached (608 bytes for 88, of which 500 are one array). In the tree nine
    blocks end so before an await; in seven the `co_return` is under an `if` of its own,
    and an `else` would be wrong. The other two are in `dns`' `resolver_impl.hpp`
    (`resolve`, with an order) and `drive`'s `open_impl.hpp` (`Other`).
  - [x] `tools/registry.py`: a type of another component declared ahead (`namespace vtr::exec
    { class open_scope; }` in `hyperv`'s `guest.hpp`) does not make its namespace the
    component's own: it broke `virtio_footprint` on three compilers. (The lead,
    2026-12-27.)
  - [x] `rewrap.py --fix` leaves out what `plan.py write`, `indexes.py write` and the other
    generators make, and `usage.py status` names all that is missing in one run: what a 12m
    item must have before there is one, and what the other sections lack when one is
    missing. (The same.)
- [x] **N135.** Small ones for gates. (Self-review of tools batch 17, 2026-12-26.)
  - [x] `tools/gate_watch.py`: a test without a recorded time gets "still running" after two
    minutes, not 30 s (about ten harmless notes in `drive`'s gate).
  - [x] A gate that runs `ci.sh deps` again although a pass is on record says why
    ("linux-asan was configured since it passed at 13:05"; `gate_record.deps_again`).
  - [x] `commit_checks.py --commit FILE [PATH...]`: checks the whole tree and commits the
    part.
  - [x] `merge.py tests` and the gate (step `sizes`, `tools/size_tests.py`) also run the tests
    of other components that compare a size or a count of a program with the change in it
    (`*_cost_runs`, `*_frames`, `*_bench_counts`): `dns-windows`' resolver grew by 152 bytes,
    its gate and the check round passed, and `net_windows_guide_cost_runs` failed on main
    for hours. With the resolver grown again the gate's step fails in 46 s.
  - [x] Its cost for a change to `core` or `coro`: these reach all 36 of linux-clang's, 3 min
    3 s when compiled anew (3 jobs, load 8 to 16). So 12 run on each preset, first those of
    the components that name the changed one, and a line names the rest with their command.
  - [x] `merge.py tests -p PRESET --run` of a preset that has no test of what changed says
    "NOTHING RAN" and passes; a name that is no preset is refused, and a default run of
    nothing is still a failure.
  - [x] What `check.py warm` saves on a cold tree: nothing with 3 jobs. The eight builds of
    `arena`'s gate without ccache took 13 min 15 s side by side (3 presets, a job each) and 13
    min 22 s one after another with all 3 jobs. What it brings then is that it runs while
    something else is done.
- Under "N154. From the self-review of a device's program on a desk (2026-12-27)":
  - [x] After a crash of the machine, `tools/half_written.py [--delete]` finds what a
    build left half written: objects, archives and programs that are empty, begin with
    zeros or have lost their end. `ninja` took a `clipboard_day` of 18 MB of zeros for
    built. The compiler cache is left out: ccache makes a broken result anew by itself.
  - [x] `check.py gate` prices the tests of a component that never ran on a preset from
    its tests on other presets of the sort, else from the middle one of all components of
    all checkouts: from the one component timed here it refused three times for 8 min 56 s
    that were 16 s.
  - [x] No tool's search of the tree follows a link: `py_lint.py` refuses an added
    `recursive=True` and `followlinks=True` (`glob` with `**` follows, `pathlib` does not;
    `tools/` had one more, over QEMU's directory). A link in `build/scratch` to its own
    worktree kept `gate.py`'s `cmake_dep_names` busy for 80 minutes in a commit (that one
    is repaired with the batch "a disk in one line").
- [x] **N155.** From the self-review of a disk in one line (2026-12-27).
  - [x] `check.py gate` goes by its upper estimate when most steps are guessed: it said
    "likely 11 min" of eight components, 39 of whose 41 steps had never run there, and was
    stopped after 29 minutes with 27 steps to start.
  - [x] A shorter gate for a component of which only examples and guides changed: lint,
    release, and the changed examples on linux-asan (`--only
    lint,release,careless,examples`, `tools/gate_examples.py`; 40 s for one of `arena`).
- [x] **N174.** Frame budgets that no build checks are gone, and `frames.py check` fails
  on new ones (tools batch 28, 2026-12-28). 20 `*frames*.json` files held budgets for
  hosted builds without async frames (`GNU-Debug`, `Clang-RelWithDebInfo`), beside those
  with `-async`; every hosted preset that runs these tests has `VTR_ASYNC_FRAMES` on, so
  nothing read the first ones. Copied ones in `drive` were up to ten times too wide, and
  no check said so. (A thousand bad days for a drive, 2026-12-28.)
  - [x] `coro`'s stay: `coro_off_frames` reads them, which the spec's `without_async`
    says. A build with the option off now skips the other 19 specs' tests (exit 77): only
    somebody who configures one by hand, with the compiler and build type of a preset, ran
    them.
  - [x] The other way, a build with the option off that checks them all, was not taken:
    it is the same code without the option's members, so what grows there grows in the
    budgets that are read, and each gate of 14 components would build its tests twice.
- [x] **N149.** From the self-review of a device that joins a real network (2026-12-27).
  - [x] A namespace trial as a tool, `tools/netns/cable_trial.py` over `sweep.py`: a
    program, the server's options, and a list such as `3:off 14:on` for the cable; it
    prints both logs as one, by time. With a sweep over the length of an outage: a fault
    that showed only from 11 to 16 s was found by chance.
  - [x] `usage.py refresh` keeps each `...` of an output where its line, or the lines
    around it, still match, and prints what it could not place.
  - [x] `check.py warm` gives each preset four jobs at least, so that with few jobs they
    build one after another: linux-asan built alone on one job for eight minutes. That a
    finished preset gives its jobs to the others needs ninja 1.13's job server; 1.11 is
    here. With eight jobs the last preset may still build on four.
  - [x] `commit_checks.py --commit` refuses a message file that is older than the last
    commit.
- Under "N148. From the self-review of a drive's smaller erase (2026-12-27)":
  - [x] `size_table.py COMPONENT --alike` names the rows of `sizes.json` whose code
    differs by less than 1 % though the programs do different things: one of them links
    the other's steps. By hand it was 42 KB in an image that calls `erase_whole_disk()`.
    Over both tables of the tree it names one pair, `drive`'s `append()` with all letters
    and with `ascii_letters`, 576 bytes apart: a choice, not another call's steps.
- Under "N147. A build folder that exists follows its preset":
  - [x] `check.py`'s `ensure_configured` compares what the preset gives, inherited and
    included values too, with `CMakeCache.txt` (`tools/preset_cache.py`, 2 ms a call), and
    configures again where they differ, with a line that names each variable. A variable
    that the preset no longer gives goes; one that no preset names stays. Two processes
    never configure one folder at once. `build`, `test`, `gate`, `precheck`, `warm`,
    `lint`'s clang-tidy, `insn.py`, `probe.py`, `size_table.py`, `footprint.py`,
    `frames.py try`, `readme_image.py --build` and `mutate.py` go through it.
    (`tools/tests/test_preset_cache.py`; tools batch 22, 2026-12-27.)
- [x] **N146.** `check_release.py` compares the titles of the hazards in a README with its
  CHANGELOG below 0.4.0 too, once that has a "- Known hazards:" item (70 of 176
  components). It found 9 titles of 6 components that the CHANGELOG lacked, one of them
  renamed (`arena`), and from 0.4.0 on 3 more, whose titles take two lines and were never
  looked at (`uring`, `executor`): all are named now. An old title that a CHANGELOG still
  has is not reported: entries keep what was true at their release. (Self-review of
  `service_browser`, 2026-12-27.)
- [x] **N142.** Two silent wrong answers. (Self-review of tools batch 20, 2026-12-27.)
  - [x] `commit_checks.py` refuses a message whose subject the branch's last commit has,
    merges aside: twice in two batches a commit took the text of the last one, because the
    Write of the new text had been refused. It happened six times in 7,716 commits.
  - [x] `insn.py` builds a program of `build/PRESET` before it counts it, with every option:
    without `--base-headers` it counted the last build, whatever the tree was by then.
  - [x] Closed without the change: `plan.py` naming the open items whose words a commit
    has. Tried on the last 50 commits: by the subject's words 112 hints on 42 commits, of
    which 11 were right, each an item that the commit itself had changed already; by an
    option or a name that an item quotes, 2 hints, one right. Instead a batch tries each
    request first, as batch 21 did with N1 to N6: two of its eleven were there.
- [x] **N141.** `frames.py try --copy` and `insn.py --base-headers` (both through
  `tools/frames/try_copy.py`) take a header that the tree does not have, for another copy
  to include, so a variant that splits one in two can be tried. (Tools batch 20,
  2026-12-27. First use: `tcp.hpp`, 1,091 lines, with its congestion control in a header
  of its own: no instruction and no frame changes.)
- [x] **N144.** What was not run is not told as run. (Self-review of the network program
  on Hyper-V, 2026-12-27.)
  - [x] `check.py gate` without `--only` fails, before its first step, while a mutation
    entry that the branch added has no verdict. It printed the list as a note: 41 entries
    were committed as "all run" that had not, and ten of them survived when they did. One
    whose oracle skipped when it was run on this machine stays a note.
  - [x] It marks a test that took over three quarters of its time limit: one took 58.5 s
    of 60 and passed, and failed the next gate after 11 minutes.
  - [x] `source_lint.py` asks for `panics_with` where a test says `panics(`, as a ratchet
    (`any-panic`; `tools/lint/backlog.py any-panic` counts what is left): any panic
    passes the latter, and three of the batch's were the wrong one.
- [x] **N139.** Faults that need a certain time between two programs, or a slow kernel.
  (Self-review of the computer's own name, 2026-12-27; tools batch 20.)
  - [x] `tools/netns/sweep.py`: a sweep over start times, with two commands, a range, a
    step, a count and the line that means a conflict; it prints the times against the
    failures. Next user: 12m's open second in which avahi still renames the computer. Its
    first run on that says more than a second: with avahi started 8.4 to 10.4 s after
    `net_linux_coffee`, 13 of 55 trials renamed it, and none of 25 from 10.6 to 11.4 s.
  - [x] `tools/netns/hold_links.py`: holders of the kernel's lock of links (rtnl) for a
    given share of the time, in a namespace of their own. The repaired
    `net_linux_links_netns` passed 5 of 5 runs beside them; before its repair it failed
    5 of 10. One holder with long holds finds little (1 of 14): the line in front counts.
  - [x] `commit_checks.py --commit FILE PATH...` checks the mutation specs as the commit
    will hold them, in a checkout of it, and compiles the mutants of its specs only.
- [x] **N138.** Two comparisons that were made by hand with copies. (Self-review of
  raster's speed, 2026-12-27; tools batch 20.)
  - [x] `browser_bench.py --ab OLD NEW`: two builds' modules in turn in one page, with the
    median and the spread of each, and a mark where the runs of the two overlap. Next
    user: the next change of `curve_ink.wasm`. Contour's module has no
    `vtr_browser_benchmark` yet, which it needs first.
  - [x] `insn.py --base-headers DIR` takes a folder of headers in place of a revision, for
    a variant that is not committed.
- [x] **N137.** Four that answered another question than was asked. (Self-review of what a
  drive may erase, 2026-12-27; tools batch 20.)
  - [x] `careless.py drive` takes a component's name as `--component` does, and says so.
  - [x] `careless.py`'s last line counts examples that take no word and no input apart
    ("none of 4 example(s) ...; 4 take(s) no word and no input"), not as tried.
  - [x] `check.py test NAME "CASE"` finds the case when `NAME` is divided
    (`drive_erase_test` is `drive_erase_test_1` to `_4`), and without a case runs all
    parts. Any part's number did find it before, since a FILTER runs the whole binary.
  - [x] `footprint.py diff --symbols --by-function`: a coroutine's body, start and
    clean-up as one line, sorted by the sum, and the total by part (`by_function.py`). It
    took a script to see that 27.0 of 38.9 KB were coroutines and 1.3 KB the table that
    was suspected. Next user: the drives' "An image that erases with a drive" in 12m.
- Under "N131. careless.py says in its last line when it tried nothing, and check.py test names what a test left in the temporary directory":
  - [x] `check.py test`: each test gets a temporary directory of its own (`tools/test_tmp.py`,
    TMPDIR, on Windows TMP and TEMP), and a `[note]` names what it left there. A failed
    test's stays until the next run. All tests of `ioring`, `net-windows`, `net-linux`, `wav`
    and `web-server` left nothing; the folders in Windows' own were `vtr-browser-*`, of page
    tests that were stopped, and one of an old `net_windows_secret_file_test`.
- [x] **N134.** A limit on counted instructions, as `frames.json` is one on frames: a
  `counts.json` beside a component's benches (case, iterations, instructions on
  linux-clang), and `vtr_benchmark(... COUNTS ...)`, whose test `NAME_counts` compares it
  by `insn.py` (`tools/perf/counts.py`). Over 5 % more fails, and the commit that wants it
  raises the count with its reason; over 5 % fewer asks for the lower count. `drive`'s
  calls had become 10 to 29 % dearer through a gate, a reader and a round of checks.
  (Self-review of `any-drive`'s follow-ups, 2026-12-26; tools batch 18.)
  - [x] How steady a count is: ten counts of each of nine cases, each with another
    environment, lay within 0.024 % of each other at a load of 22 to 62, and a build from
    nothing without ccache within 0.02 %. A case takes 1.2 to 3 s; the tests of `drive` (5
    cases) and `fat` (6) took 5 and 10 s.
  - [x] Another processor counted otherwise: a `rep movsb` counts once for each byte, so 64
    KiB written to a file were 73,430 instructions here and 14,030 with it masked.
    `insn.py` masks what differs, in every run.
  - [x] Users: `drive`, `fat` and `charconv`. With `drive` as it was before the repair of
    its names (a736b9195) the four calls are 18.4 to 35.6 % over the limit, and `fat`'s
    `stat` 5.7 %.
- [x] **N121.** `tools/repeat.py TEST_FILE [N]`: one test file eight at a time for N rounds,
  each kind of failure once with its count: how a test that fails 4 times of 200 is found
  and proven repaired. `tools/repeat.py N -- COMMAND` too, with the spread of the times and
  the log of the slowest run and of each failure. (Self-review of tools batch 16; 12m
  careless-gate, 2026-12-26; tools batch 17.)
- [x] **N129.** `merge.py tests` runs, and the gate names, the tests of a component whose
  script, page or CMake file names a changed file of another (`tools/named_files.py`):
  hello-web's pictures were retaken, `website_hello_test` reads their rows, and nothing
  had named it. `merge.py tests` also runs the page tests, which only wasm has and no
  merge ran. And a preset in which no changed component has a test is no failure of
  `merge.py tests --run` when the others ran. (The PC's lead, 2026-12-26; tools batch 17.)
- [x] **N132.** A page test on Windows no longer lacks a file now and then
  (`website_bare_test_runner` failed once with "Uncaught" and no more). Edge asks Windows
  for a random port for each connection (`TcpPortRandomizationWin`), and 14 of 200,000 new
  connections ended with "no buffer space" (10055) before anything was sent, about one in
  14,000: a style sheet did not arrive, and `letters.js` could not read its rules. The
  feature is off (`tools/browser/browser.py`): none of 120,000. An error that belongs to a
  frame without scripts is told by its own words, and a style sheet that cannot be read by
  its address. (The PC's lead, 2026-12-26; tools batch 17.)
- [x] **N128.** Three tools say more of what stops them. (12o studio-redesign, 2026-12-26.)
  - [x] `run_page.py` says at once that a test page does not parse, or lacks a script, where
    it said "no report from the page" after a minute.
  - [x] `mutate.py` leaves out the entries of a test that fails without a mutant, names them
    and runs the others (exit status 1), where it refused the whole run.
  - [x] `mutate.py --union` says that it was given two conflicted specs, and the calls that
    resolve them, where it ended in a traceback.
- [x] **N127.** `tools/probe.py FILE --against REV` compiles a probe against the headers
  of a base revision too, and says whether the machine code is the same; with `--sizeof`
  or `--insn`, both answers. (12o third color, 2026-12-26.)
- [x] **N116.** `careless.py` writes bytes that are not text as escapes (NUL bytes in its
  log made `grep` hide every bad line); `--bad` prints the bad lines only, and those that
  are known stand in `tools/usage/careless_known.json` with their reasons and count for
  nothing, until one is repaired and still listed; "a full disk" says which file was lost,
  or `stdout`. (12m end-of-output, 2026-12-26.)
- [x] **N126.** `tools/footprint/size_table.py COMPONENT` builds the programs that a small file
  names and prints the README's size table, or says that the table is old; and a gate
  says when a test is far past its usual time ("still running, usually 1 s"). (12m
  any-drive, 2026-12-26.)
  - [x] The gate's half: from five times the usual time and half a minute, and again each
    time that has doubled (`tools/gate_watch.py`).
  - [x] The size table: `tests/sizes.json` has the rows, `vtr_size_programs` the programs.
    `drive` has one, of which three rows of five differed from its README by 144 or 208
    bytes of code.
  - [x] [fat](../../libraries/storage/fat/README.md)'s table: all five of its rows differed, the
    first by 592 bytes. And a check of the tables that nobody has to start: the tests
    `fat_size_table` and `drive_size_table` on linux-clang (tools batch 18). They fail over
    2 % or 256 bytes, whichever is more; a gate runs them for a change below, too. Building
    the six programs of one took 11 and 18 s, the comparison 0.3 s.
- [x] **N124.** `look.py --sheet`: a page's pictures at several widths, before and after, on
  one sheet; and a gate's note on entries without a verdict names exactly those in its
  command. (12q runner-letters, 2026-12-26.)
  - [x] The note: a command for each spec, `--only 1-2,80`. The one before took what a later
    change can affect too, 62 entries where the gate had named two.
  - [x] `look.py --sheet FILE.png`, with `--before DIR` for the pictures of an earlier run
    and `--scale N`; the browser draws it.
- [x] **N125.** `tools/fuzz/campaign.py --merge` says how many files it added and deleted, and
  how many with names of their own stay. That it deleted named seeds too was not found
  again: they have stayed since 2026-12-23, and a merge of `studio_link_fuzz` (30 s, 158
  seeds) deleted 36 files, all with libFuzzer's names, and added 477. (12o third color,
  2026-12-26; tools batch 17.)
- [x] **N123.** A `*_fuzz_replay` test has a limit near its usual time, 60 s times the
  preset's scale (`vtr_fuzz`; most end within a second, the longest recorded one took 17 s
  on Windows, and 37 s under an emulator, whose limit is 1200 s): when Clang's code for
  `exec::run` looped, `any_drive_fuzz_replay` held the gate for the 3600 s after which
  `tools/gate.py` stops a whole preset. (12m, files on a card of any kind, 2026-12-26;
  tools batch 17.)
- [x] **N115.** The gate of a component with a new public header runs
  `consumer_every_library` as its step `consumer` (22 s from ccache; 84 to 92 s with a header
  that ccache does not know, at a load of 16, so its limit is 240 s and no longer 60). Two
  libraries had one name in one namespace, and only the outer tier's dependents saw it,
  after 16 minutes. On a failure the test prints the compiler's first errors alone. (The
  PC's lead, at the merge of `web::serve`, 2026-12-26; tools batch 17.)
- [x] **N114.** `tools/check.py test A,B -p P` ends with a count, `6 of 13 passed, 7 not in
  this preset`, when it left some out; and `gate --presets P --only tests` leaves out, with
  a line, a component that has no test there, whose verdict is then `NOT TESTED`. It still
  fails when none of its components has one. (From the self-review of 12l's careless.py,
  2026-12-26; tools batch 17.)
- [x] **N113.** `tools/check.py warm NAME[,NAME]` builds side by side what the tests and the
  probe of a gate of these components need (`tools/warm.py`), and a gate names it beside its
  estimate when two presets or more never tested its components here: a gate of eight took
  29 minutes, 17 of them builds one after another, and 9 min 26 s once built. (From the
  self-review of `web::serve`, 2026-12-26; tools batch 17.)
- [x] **N112.** `tools/check.py affected-tests -p all`: every preset that has a test of the
  header, configured or not, in half a minute (`tools/preset_reach.py`); and the gate's step
  `models` runs those that a changed `testing/` header reaches and only other presets have,
  six at most, the others named with their command. A changed contract had broken
  `kernel_gem_zcu102_qemu`, and no gate booted it. (From the self-review of coro's second
  batch, 2026-12-26; tools batch 17.)
- Under "N110. tools/usage/careless.py misses nothing in silence":
  - [x] It runs the tests that a test's fixtures require and builds what is missing (five
        whole runs did not try `wav_meter`, whose input another test writes); it ends with
        one list of all that was not tried, each with its reason; it does not run programs
        that a mutation run left in `build/`. `--all` runs every example once, where a
        search of the sources chose before: that had left out those that read their input
        by `scanf` or name their words other than `argv`, with 19 bad runs among them.
  - [x] It prints the seconds of each part when a run is more than 10 s over its limit,
        and takes results as they come, so that a slow example hides no bad line behind
        it: the same 9 s over `fat,exfat,dns,web-client`, which showed 3 of 24 examples,
        now show 6 and 8. The limit kills its processes, where `Pool.terminate()` waits
        for them without a bound. (12m careless-gate, 2026-12-26; tools batch 18.)
- [x] **N118.** `commit_checks.py` says a failure when it has one: a line of 120
  characters, found in 0.9 s, was told after the 65 s of the tool tests. (Tools batch 16.)
  Each check is told as it ends, and ten seconds after the first failure those that still
  run are ended and named, since who waits for the command sees nothing before its end;
  `-k` waits for all, as `merge.py check` does. The same line is now told in 0.3 s, and
  the command ends after 10.6 s. (Tools batch 18.)
- [x] **N120.** `vtr-worker.md` says that `check.py gate` prices itself, and names `mutate.py
  --touched` for a change of a type or a name. (Tools batch 16.)
- [x] **N109.** `check.py gate` says its price first and, over 20 minutes, runs nothing
  without `--yes`; it prints that command and that of a part which fits
  (`tools/gate_price.py`). A new worktree's gate, the dearest one, had no estimate at all:
  it takes the times of the repository's other checkouts. Half of 27 first gates in the
  records here were within 30 % of it, from a quarter of the time to 1.6 times it, and
  half of 20 second ones within 20 %. Real ones of `arena`: cold 4 min 1 s against 10 min
  4 s (at a load of 28, with a changed tool), warm 3 min 58 s against 3 min 28 s; and
  `fat` cold 13 min 26 s against 25 min 36 s. The line says when steps run here for the
  first time, and that this has taken up to 4 times as long. And
  `check.py test --dependents A,B` runs the tests of other components that are built from
  these, as `affected-tests` finds them: 24 tests of `fat`'s users in 22 s; 620 of `ip`'s,
  likely 49 minutes, are refused without `--yes`, in 13 s. (From the self-review of the
  coroutine lifetimes, 2026-12-26; tools batch 16.)
- [x] **N108.** Small ones of the gate: `check.py test` looks a list of names up with one
  ctest listing, not one for each: 120 tests in 45 s, not 160 s, and `--plan` of them in
  1.6 s, not 52 s. (They ran side by side already, each in a ctest of its own for its log,
  time limit and memory; one `ctest -j3` for them all took 33 s.) `--check-spec` remarks
  on a variable that the CMake reader does not know only where a test depends on it: no
  preset has such a remark now. And tests/freestanding's two longest probes are seven
  files: a probe step from nothing took 49 s, not 65 s, on kvm-x86_64 (its longest file 16
  s, not 59 s), and 50 s, not 53 s, on qemu-cortex-m, with 3 jobs. (From the self-review
  of tools batch 15, 2026-12-26; tools batch 16.) Found beside: `--check-spec` over all
  specs read 13 presets one after the other, 62 s of each `ci.sh deps`, and reads four at
  a time now, 29 s.
- [x] **N107.** `mutate.py --touched [REV]` names the entries that a branch's change left
  without their line, and compiles the mutants of its new entries, of the changed files'
  and of those of each file that includes a changed header, the likeliest first, in 220 s
  (`tools/mutate/touched.py`). A new parameter of a function of `charconv`, behind 224
  entries, took 42 s and named the two that it broke. (From the self-review of Windows'
  trust, 2026-12-26; that `commit_checks.py` leaves alone the lines and mutation entries
  that a merge brings landed with tools batch 15; tools batch 16.)
- [x] **N106.** `check.py gate` says at its start how many commits main is ahead; and it no
  longer prints "not passed on windows-clang at this code" for components whose
  windows-clang tests just passed: the note's digest left the header sets out, which the
  record's holds. (From the self-review of the test network, 2026-12-26; tools batch 15.)
- [x] **N105.** `check.py test -p windows-clang A,B`: a test that only another preset has
  is skipped and named when others of the list exist; the option `--skip-missing` is gone.
  (From the same self-review as N104; B61, tools batch 15, 2026-12-26.)
- [x] **N104.** Runs an example carelessly, `tools/usage/careless.py NAME`: one that takes file
  names with none, a directory, an empty file, half a file, a missing one, and one file
  under both names; a line for each with status, signal, and whether the input changed.
  Good input comes from the example's own test. (From the self-review of 12l's first
  programs, 2026-12-26.) Over the tree it found 8 examples that a directory ends with an
  exception, and 6 that succeed or say nothing when a file is missing or wrong; repaired
  but for the next line. A command line that does not succeed again in the trial's
  directory is `untested`, not `ok`.
  - [x] It tries output that cannot be written (`/dev/full`, a full disk); the same
        command twice, and after a failure; the program's own and derived files (`.part`,
        the key) emptied, cut, a directory, or somebody else's; what a driver writes into
        a pipe, empty, cut, in two pieces, without its last line end, or with one line of
        5,000 characters; words too many, `1,5`, `10x`; `./x` and another folder. Each run
        can write to one directory alone and leaves no process. (From the self-review of
        12l's first programs, part 2, 2026-12-26.) Over the tree, in two minutes, it found
        55 bad runs in 37 examples; the PC's are repaired, but for the drives' (next
        line).
  - [x] An example that is not built is built first (N110).
- [x] **N103.** The scripts, hosts, tests and components in the root README's `sh` blocks
  are checked to exist, by `tools/usage/usage.py check`, which `commit_checks.py` runs
  after a change of that file. (From the self-review of the root README, 2026-12-26; tools
  batch 15.)
- [x] **N102.** `check.py gate --changed` takes the components that a branch changed,
  documents included, in place of a list typed by hand (it did already); and
  `mutate.py --check-spec`, for a test name that it does not find, names the variables of
  CMake's that its reader does not know, with the condition that it took for empty. The
  reader knows the compiler's id now, the one that was missing. (From the self-review of
  net-windows, 2026-12-26; tools batch 15.)
- [x] **N101.** `tools/build_diff.py PRESET [PATTERN] --base REV [--to REV]` names the
  programs that link or compile something in one tree and not in the other, by two
  configures and no build (78 s for windows-clang). Programs had lost a guard in a change
  of `cmake/vtr.cmake`: its first line names them. (The same; tools batch 15.)
- [x] **N100.** `run_page.py` and `look.py` name each file of a page that never arrived,
  the one with every failure of a page and the other with the picture (exit 1). A picture
  without its style sheet had come once in some 50: Windows' lack of room for a random
  port, which `browser.py` no longer asks for since 2026-12-26. (From the self-review of
  the website's three previews, 2026-12-26; tools batch 20.)
- [x] **N99.** `commit_checks.py --message FILE` looks at the message file first and fails
  at once, and `check.py test` offers the nearest names (`_runs` first) for one that it
  does not know. (From the self-review of `web::client`, 2026-12-26; tools batch 15.)
- [x] **N95.** `check.py gate contour-windows` finds the component's four tests on
  windows-clang: `tests/windows` builds it in `vtr/contour-windows`, where a gate looks, and
  no longer in a directory of its own, which gave "unknown target 'vtr/contour-windows/all'".
  `test_cmake_tests.py` refuses an application that is built elsewhere. (Contour's refit,
  2026-12-26.)
- [x] **N151.** A page's report that lost its connection is sent again, up to five times
  (`send` in `tools/browser/page.js`, for `run_page.py`, `look.py` and `words.py`;
  `said.js` for errors), and of two that arrive the first counts. On a loaded machine a
  gate had failed with "TypeError: Failed to fetch" in place of what the page said; a
  server that drops the first connections shows it each time. A page that reports success
  while its own error is still being sent waits for that. `look.py` took a page that never
  reported for a good picture, and says so now. (Tools batch 22, 2026-12-27.)
- [x] **N143.** One form of what page tests ask, from that self-review (2026-12-27; tools
  batch 22).
  - [x] `tools/browser/page.js` has `inSight`, `isSeen` and `reached` (does a finger 14
    pixels beside the middle hit it), which the website's and the studio's tests each
    wrote for themselves.
  - [x] `check_site.py audit`: per page, width and letters, what is wider than the window,
    under 24 pixels high or under 12 pixels of type; `words.py --sizes` has it. What it
    found at its first run is N152 below.
- [x] **N152.** `check_site.py audit` finds nothing on the site's 7 pages but what is kept
  so by decision and marked in the page (`data-kept`), and is `website_audit_test`. It had
  found something on 5 of them. (Tools batch 22, 2026-12-27.)
  - [x] A finger's room of 24 pixels or more, and nothing moved: the 139 links to a guide,
    the 12 to a board's tests, hello-web's `/ntp` buttons, and in the studio "How this
    works" and the "×" of a line.
  - [x] Type of 12 pixels or more, in lines as high as before: the first page's program
    from 432 to 768 pixels, and the studio's glance at both themes on a telephone.
  - [x] Kept small, by decision: the first page's program under 432 pixels (11.2), where
    up to three of its lines more would take two; and the names of the color pairs up to
    400 pixels (10.0 to 11.2), where "Evenly apart" would take two lines and, in the
    runner's letters at 320, two names would go beyond their box.
  - [x] Kept low, by decision: the lines of hello-web's program in the wide layout (21),
    which touch each other, and the parts of the studio's previews (18 to 23). These are
    pictures of a page, though a click on one gives it a color of its own.
- [x] **N153.** `website_first_test` asks that the code on the first page ends with what
  is beside it, over 800 pixels, and that the link there ends less than 100 above, so
  `examples/website/tests/mutations.json` #166 ("the code and what is beside it do not end
  together") is killed. The old check asked only for one direction. (Tools batch 22's
  follow-up, 2026-12-27.)
- [x] **N93.** `mutate.py`, stopped by a signal, prints the command that goes on with the
  rest, with `--skip-proven`, when it proved something (the gate that ran two of the
  website's tests is C72, done). `tools/browser/look.py` builds a page and takes it at given
  sizes. (From the self-review of the demo songs, 2026-12-25; tools batch 20, 2026-12-27.)
- [x] **N91.** Three from the self-review of the page of Contour. (2026-12-25; tools batch
  20.)
  - [x] `tools/browser/look.py` takes a script to put into the page: `script=FILE`.
  - [x] `check.py test` takes a word that names several tests: `--like WORD`.
  - [x] The check for words cut off or on each other runs over every page of a site:
    `tools/browser/words.py --site DIR`. It found none on the site's 7 pages.
  - [x] The tests of the first page, hello-web, the lists and Contour's looks look at the
    words after each change that they wait for (`reader` of `tools/browser/words.js`):
    none cannot be read. Tried with faults put into the built pages: a long file name cut
    without "..." and a cut word on "Pause" are seen by it alone; answers and guides on
    one line, and two words under the curve on each other, also by the tests' own checks.
    The words that ba8dff9d5 moved apart were near each other and not on each other,
    which it does not tell; `contour_looks_test.html` keeps its own checks for that.
- [x] **N86.** `merge.py tests` for a component whose name is in many tests (`web` on
  kvm-x86_64: 64) keeps the component's own as `tools/own_tests.py` has them, an image's
  test that the root `CMakeLists.txt` registers among them (`web_match_qemu`), and
  `--run` on a preset without any test fails: that is no pass. (The PC's lead, the
  router's merge, 2026-12-25; tools batch 15, 2026-12-26.)
- [x] **N81.** `winvm.py ask SCRIPT.ps1` runs a script in the machine and prints its
  answer, `run --again PART` does one part of the experiment again, and `run --only PART`
  does it alone; the loud bass without an effect is a step of it. (From the self-review of
  13d's Windows experiment, 2026-12-25; built with the installer.)
- [x] **N78.** Six tests failed on linux-aarch64 on an x86-64 machine, all through
  qemu-user or the build for it and none by a fault of the library (the PC's lead,
  2026-12-25; the same at 3f0e5a383 and f78de838e). `usage/run_example.py` drops the line
  `qemu: uncaught target signal`, and only where qemu runs the program; `gheap_misuse.py`
  does the same (`gheap_example_runs`, `gheap_misuse_runs`). One case of
  `allocators_hosted_huge_test` and three of `gheap_linux_test` skip where
  `/proc/self/smaps` does not show a mapping of the test's own as it is, which each finds
  out by looking: qemu-user answers with a file of its own. And
  `footprint.py --atomics-only-in` knows the calls that `-moutline-atomics` puts in place
  of the instructions, in an object and in a linked program (`gheap_heap_footprint`,
  `gheap_page_footprint` called themselves vacuous).
- [x] **N77.** From the self-review of tools batch 13 (2026-12-25): `sweep.py --names`
  prints every source or header with an error, not one and a count; it checks the header's
  own component first and then one source of each other one, so that a run cut by its
  limit says more; the `headers alone` step fails for a header that was not checked though
  a preset of this machine builds its component. And `prechecks` and `windows_note` moved
  out of `tools/gate.py` into `tools/gate_checks.py`.
- [x] **N76.** From the self-review of the `.local` names (2026-12-25), where a MUST
  without a row was missing from a question to the owner:
  `tools/compliance/rfc.py NUMBER WORD` prints each sentence of an RFC that has the word
  and a MUST, SHOULD or MAY, under its section, and `--section N` one section (which N12
  asked for). For 6762 and `.local`, section 3's MUST comes first, and section 21's MUST
  NOT on the search suffix is there. An RFC without capitals (1035) is searched for the
  small letters, and that is said. `compliance.py uncited RFC` lists the sections with
  such a sentence that no row of the matrix names: 10 of 6762's 52, 29 of 8446's 76, 34 of
  1035's 47, and 3 of 9293's 35, whose rows cite the RFC's own numbers (MUST-60). It is a
  list to ask for and no check, since many are appendices and introductions. A matrix that
  names no section is left out, and that is said.
- [x] **N69.** `usage.py status` names a README's missing Files section also before the guide
  is done: its `release` step did already, once a component has more than three files, and a
  test holds it now. (12m a-program-is-its-tasks self-review, 2026-12-25.)
- [x] **N74.** From the 12m data-in-and-out self-review (2026-12-25): `commit_checks.py`
  reads the added lines (`git diff --check`) and runs `tools/boards.py check` when a
  component changed: a stale board page stopped a gate after 93 s, and a blank line at a
  file's end came as far as the lead's merge. `check.py test` prints a skip known on this
  machine as `[SKIP]` with its reason, and ends with 4 where nothing failed.
  `mutate.py --since` selects no old entry when a `CMakeLists.txt` only gains tests or
  targets, the `if` and `foreach` around them included (it took all 283 of a component,
  114 of them as "build"). `check.py gate` names, on a machine with the windows-clang
  toolchain, the components with tests there that have not passed at this code, with the
  command, and `gate --only tests` is remembered as the whole gate's tests are.
  `sessions/stats.py --waits FILE` lists each wait of over a minute, and the command it
  was for.
- [x] **N73.** From the second self-reviews of 13d's audio effect and 12m's
  a-program-is-its-tasks (2026-12-25): `check.py build -p A,B` builds on each preset (the
  lead's round lost a step to it too); `indexes.py` counts ranges of finding ids in
  backticks; `tools/sweep.py HEADER` checks the syntax of every source that includes a
  header, on each preset, one line for each distinct error, within a time limit;
  `probe.py --same-code OTHER` tells whether two versions of a probe give the same machine
  code, function by function, and `probe.py --sizeof TYPE` a type's size and alignment,
  both on any preset.
- [x] **N72.** From the 12m numbers-and-text self-review (2026-12-25): `commit_checks.py`
  runs check-deps for C++ and CMake files, and names a changed `.cpp` that nothing builds;
  `usage.py status` without a name says that a name gives the reasons for a FAIL;
  `tools/README.md` shows `check.py test --component-set A,B`, the changed components on a
  preset that has them; `tools/footprint/call_cost.py FILE` prints the bytes that each
  call of a list adds with both compilers at `-Os`, the first and each further one, for
  decision records.
- [x] **N75.** Every public header of `platforms/web-host` compiles as the first of a
  source, and with them all 1,130 of the tree (`sweep.py --alone --all`): three includes
  were missing, `ipv6_option.hpp` in the simulated host's `vtr/web/app.hpp`, the option's
  own header in its `host_zoned_display.hpp` and `reports.hpp` in the UEFI host's
  `uefi_services.hpp`. (Tools 13, 2026-12-25.)
- [x] **N71.** Every public header compiled first and alone, `-fsyntax-only`, as a check:
  `tools/sweep.py --alone` with the headers, `--changed` or `--all` (1,109 headers in 69 s
  with eight jobs), and `check.py gate` and `precheck` do it for the changed ones (0.3 s
  for one). Those in a `detail/` directory are left out. The request: 49 s for 938 headers
  with ten jobs, less for the changed ones, so it fits a gate. `consumer_every_library`
  includes them one after another, which hides what an earlier one brings, and runs only
  when a change selects it: `devicetree/board.hpp` did not compile for a program that
  included it first, for hours, and `hyperv/testing/blank_disk.hpp` lacked an include.
  (The Windows PC's lead, 2026-12-25.)
- [x] **N70.** From the 13d audio-effect self-review and the tools batch (2026-12-25):
  `decisions.py governs --write NNNN...` rewrites the named records only; `merge.py tests`
  runs hello-web's tests for a change to `platforms/web-host` alone; and `probe.py -p
  windows-clang` compiles as that preset does and runs the program on Windows.
- [x] **N68.** `commit_checks.py` checks the changed mutation specs, those that quote a
  changed file and those whose test or case a changed file may have renamed, not all 271:
  0.3 s where the whole check took 29 s. After a change to `cmake/` or `tools/mutate` it
  still checks every one. `mutate.py --quiet` says once a minute how far it is. The
  `tests` step of `merge.py` is `tools/merge_tests.py`. `merge.py commit` ends a merge
  with its message and Co-Authored-By line, and `start` says that HEAD holds the branch
  already. (The Windows PC's tools batch 12, 2026-12-25; from its self-review and the
  lead's use.)
- [x] **N67.** `tools/merge.py` merges a worker's branch in four steps, `start`, `check`,
  `tests` and `push`, where the lead gave about ten commands. Merging 13c362dd5 into the
  first parent of 7d1b8b2f8 again took 9 s: three generated files conflicted and were
  regenerated, and the tree differs from the lead's merge only in `plan/claims.md` and the
  Windows PC's notes, which the lead edits by hand. `check` took 33 s. A ratchet file that
  both sides only shortened is settled (`tools/merge_ratchet.py`); one that a side added
  to needs a hand. `tests` leaves out what a gate passed on the same files in any worktree
  of the repository, and `push COMMIT` takes one that was checked before newer merges. The
  skips known on a machine are data, `tools/known_skips.json`. (The Windows PC's lead,
  2026-12-25; the owner had asked for "ways to reduce the amount you repeat yourself to
  sub-agents", 2026-12-24.) Since then, from the lead's use: `check.py test` runs several
  tests at a time (`tools/test_jobs.py`), an application that changed is tested on
  linux-asan alone without its long tests, and `tests --run` begins with an estimate that
  names each run over 5 minutes (`tools/merge_cost.py`).
- [x] `symbolize.py` and `trace_names.py` start `llvm-symbolizer` without
  `DEBUGINFOD_URLS`, with a test each (2026-12-22).
- [x] `frames.py check --propose`, `list --instances`, `list --nested`, `elided`,
  `budget` and `diff` (15dc781d1, 7116d9b08).
- [x] `tools/lint/split_header.py HEADER` (2026-12-14), used on a committed split in
  5e84553bc (tls's `connection.hpp`); `--members` for ordinary classes (2cb0cc163).
- [x] `tools/probe.py` accepts `--` before program arguments, `tools/review_patch.py`,
  and `tools/reference/exact_double.py` (2026-12-15; the last with 12 mutations killed).

## Priority

Ordered by worker time saved (the requests' own numbers), then by how often a request was
filed, then by cost. The Windows PC's tool batches take them from the top.

1. E1: `tools/ci/run.py --help` and an option before a tier run the whole outer tier
   (1201 s for a help probe). Cheap.
2. I1: `tools/fuzz/campaign.py` builds only the named targets (28 minutes of a 120 s
   campaign were a full linux-fuzz build).
3. A1: `mutate.py --since` selects by changed line or function (77 min against 48 s;
   2.8, 4.5, 5.3 and about 4 h selections reported).
4. B1: `check.py test` and `build` refuse a whole-tree fallback unless asked (939 s plus
   1841 s for five tests; 546 s; 1,771 steps; 17 min); filed eleven times.
5. D1: `footprint.py diff` builds a base once, caches it, and diffs several targets and
   presets against it (six serial 4-minute diffs; 40 min over two rounds); filed twelve
   times.
6. A3: `mutate.py` compiles every selected mutant before any baseline or oracle and
   stops on one that does not build; filed four times.
7. A4: `mutate.py` skips entries already proven at the same code (10 of 11.7 min; 23
   min for one added entry).
8. C1: a gate's standalone step builds less, and skips when nothing it reads changed
   (327 s on unrelated CMake changes; 280 to 335 s cold builds per component).
9. C2: `check.py precheck NAME`: release, lint, naming and the 32-bit probe in a minute,
   before a gate (three gates of one batch failed only at release).
10. A5: `mutate.py --estimate` from measured costs (16/32/66 min estimated for
    35/120/115 s runs; 58 min for 399 s).
11. C3: `check.py gate --changed`: only the components and steps a branch reaches (20
    gates for 4 library changes, about 94 minutes).
12. E2: `ci.sh deps` skips its build-manifest stages for a text-only diff (211 s) and
    reads DEPS without a configure (75 s per CMake-touching merge).
13. D2: `footprint.py diff --base` (and `insn.py --base`) default to the merge base, or
    warn; filed six times.
14. B2: `check.py test --repeat N`: a failure count, the times and every failed log kept
    (flake hunts wrote shell loops); filed five times.
15. E3: `ci.sh deps` names the failed tool tests in its summary and keeps the failed
    log (a concurrent run overwrote the only record).
16. A6: `mutate.py --append-to` records `-p` and takes several mutations over one
    baseline (nine baselines for one spec; each mutant built twice).
17. B3: `check.py test` over several presets in one call, one line each; filed six times.
18. H1: `insn.py` and `bench/collect.py` select one benchmark exactly and refuse an
    ambiguous filter (a false 2x regression, a false +116%; 6 of 8 minutes on cases
    nobody asked for).
19. B22: build a past revision's binaries in a scratch worktree, for `insn.py`,
    `collect.py` and repeat counts (five worktrees by hand, then four more).
20. A7: `mutate.py --check-spec` warns when a `to` drops a parameter's only use (the
    `(void)name` rule broken in nearly every batch; six rebuilds in one).
21. E4: the two `ci.sh deps` tool tests that fail under load stop depending on wall-clock
    time.
22. F1: `decisions.py renumber OLD NEW` (110 edits for one renumber; 15 edits over 20
    files for another).
23. B4: which tests, targets and images a header change reaches, before building.
24. D3: `footprint.py diff --disasm SYMBOL` and the callees that differ between base and
    branch (read by hand each time).
25. G1: the tools the documents run by path are executable (`insn.py` four times,
    `py_lint.py`, `move_entries.py`, `split_header.py`). Cheap.
