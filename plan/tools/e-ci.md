# Tools: E. ci.sh, tiers and the deps stage

## E. ci.sh, tiers and the deps stage

*23 done: [in full](../done/tools.md).*

- [ ] **E30.** Tests chosen by their history (the owner, 2026-12-26; their words in
  `plan/rules.md`, "Tests chosen by their history"): a record of every ctest and mutation
  run, statistics over it, and `ci.sh sample 5m`, a budgeted run of what the history says
  is most worth running, mutation entries included. Linux lead, building it in
  `tools/ci/` and `tools/mutate/`.
  - [x] The record: tools/ci/history/ (store.py, record.py, snapshot.py), one SQLite store (WAL) in <git... (done: plan/done/tools.md)
  - [x] The fingerprint (fingerprint.py, graph.py, pydeps.py): (done: plan/done/tools.md)
  - [x] Decision, not the owner's: (done: plan/done/tools.md)
  - [x] The import (importer.py): (done: plan/done/tools.md)
  - [x] Statistics (history.py stats), and the sample (ci.sh sample; score.py, sampler.py, pack.py). (done: plan/done/tools.md)
  - [x] No starvation under churn (the intent review, through the lead): (done: plan/done/tools.md)
  - [ ] **The rotation's cost:** `stats --mutations` with 300 simulated samples (25 days
    at 12 a day) took 47 s over 15,693 entries, fingerprints included, and says "more
    than 300 (... 10438 still not run at their code then)"; the longest wait it found was
    27.7 days. A ranking that is kept from sample to sample (only the picks' facts change,
    apart from the clock and the jitter) would let it run to the end.
  - [x] **The outer verdict** names `ci.sh sample Nm --preset linux-gcc --tests-only
    --unreached` beside the dependents it did not reach, N the predicted minutes of
    reaching them, at most 20. runs.json keeps them.
  - [x] The real sample: (done: plan/done/tools.md)
  - [ ] **Cold prices are high:** with no tree, every target is priced at 60 s and a
    configure at 60 s, but the configure took 5.7 s and the builds came from ccache
    (aarch64_bench, 41 steps, 2.2 s), so the sample used 81 s of its 300. Prices taken
    from another worktree's `.ninja_log`, or a ccache hit rate, would fill it. The
    worker's self-review proposes the cheapest general repair: record each sample's
    predicted and real seconds and scale later prices by their ratio. Also asked: a count
    line per part in `sample`'s output, and `history.py runs --since T`.
  - [ ] **A preset with no tree** has no fingerprints for its tests (they count as never
    run at their code) and prices a configure and 60 s a target where linux-gcc's tree
    lacks the target. A coarse fingerprint from `cmake_tests.test_sources` would let such
    tests be told apart.
  - [ ] **Not recorded:** `check.py test --repeat` runs, `run.py`'s "passed alone"
    reruns of QEMU timeouts, and imported results before a snapshot existed (they count
    as runs and times, not as runs at a known code).
  - [ ] **A sample can spend its budget building:** `tools/ci.sh sample 5m` at a tree
    whose preset trees were cold (after 12g's `VTR_ASYNC_FRAMES` change, 2026-12-28)
    picked 198 tests, predicted 267 s, spent 305 s building them and ran none: the build
    is not held to a share of the budget beside the picks it serves.
  - [x] Wiring into the tiers (the Linux lead, 2026-12-27): (done: plan/done/tools.md)

- [ ] **E31.** After a tree-wide change (`cmake/vtr.cmake` and the like), the dependents
  stage takes every component in manifest order, so the components whose own files changed
  since the last completed run (the branch's) can sit behind unrelated ones: 66 of 180
  were tested and the changed `dns`, `web-host`, `hello_web`, `tls-stream` and `http2`
  groups were left among the 114 unreached. Take distance-0 components (their own files
  changed) first, then the rest by distance and manifest order. (From the live-waits
  self-review, 2026-12-28.)
- [x] E19. The last line's standalone stage builds each library's vtr_<name> target. (done: plan/done/tools.md)
  - [ ] **What it costs,** measured on the PC (load 4 to 6), not yet run here (the
    worker was kept off `run.py` itself; the next last line pays it): 98 of the 128
    components are header-only; the other 30 have 469 steps in all by `ninja -n` (http3
    61, quic 38, web-json 36). The library alone at the stage's `-j 2`, cold and then
    from ccache: http3 9.4 s and 0.4 s, crypto (15 steps) 2.4 s and 0.1 s, charconv (5)
    0.4 s and 0.05 s: about 0.16 s a step, so an estimated 75 s of builds one after the
    other, less in the stage's pool. The 128 configures, which it pays already, took
    47 s four at a time.
  - [ ] **What it still would not see:** a defect that only a component's tests show in
    an unoptimized build (crypto's secret on the stack, 5da495b41): it builds the library
    without its tests, by design. `check.py gate`'s step runs them.
  - [x] A stage that built nothing fails, per library and by name rather than by a count: (done: plan/done/tools.md)
    - [ ] `HEADER_ONLY` is matched as text in the component's `CMakeLists.txt` (a comment
      naming it would exempt a library): a `compiled` field in `vtr-manifest.json`,
      the next time `cmake/vtr.cmake` changes for another reason.
    - [ ] A dry explanation (`run.py status --explain standalone`, or a probe script):
      for each pending library, the target it will build or why it counts as
      header-only, from the configured trees, building nothing. (From the E19
      self-review, 2026-12-23.)
- [ ] **E2.** What `ci.sh deps` leaves out for a change of documents alone. (From the
  workers' self-reviews, 2026-12-13: 211 s for a text-only branch; the deps worker: 75 s
  per CMake-touching merge.)
  - [x] When every file changed since origin/main is a document (*.md), it leaves out the configure with... (done: plan/done/tools.md)
  - [ ] The dependency check without a configure: `cmake_tests.py` reads each component's
    `KIND` and `DEPS` from `vtr_library(...)`, so `check_deps.py` needs no manifest. It
    saves nothing alone: the label check and the comparison of test names with ctest's
    read the configured tree too (a configure takes 5 s on the PC).
- [ ] **E6.** `ci.sh deps --profile` prints each step's seconds (whole-stage times swing
  about 10 s with load). (From the 13h tool batch 3 self-review, 2026-12-14.)
- [ ] **E7.** Failures that say what to do: `ci.sh deps` names the phase file that
  changed when `PLAN.md` is stale, and its ratchet failure says when main has already
  pruned the entries (merge main). (From the 12g DHCP and mDNS metrics self-review,
  2026-12-17; also 0114 steps 5–6, 2026-12-17.)
- [ ] **E8.** A read-only scoped listing mode of the CI runner: with its preset selection,
  the generated test names, commands, required properties and scope identity, without
  running tests or recording ledger outcomes. (From the M5 CI scope self-review,
  2026-12-20: it would have replaced the inventory used to verify nine registrations and
  five selected tests per scope.)
- [ ] **E11.** A build-test FAIL line shows the failing test's time against its timeout
  and the machine load. (From the 13j Block devices self-review, 2026-12-14.)
- [ ] **E12.** `ci.sh compliance` skips itself when no matrix and no cited file changed
  since its last pass. (From the workers' self-reviews, 2026-12-13.) Not worth building
  now: the whole stage takes 1.7 s (the PC, 2026-12-23, load 4, `build/linux-gcc`
  configured).
- [ ] **E13.** A `ci.sh finish` runner for the report-time checks, one summary line each.
  (From the RP1 PWM, I²S and ADC self-review, 2026-12-14.)
- [ ] **E14.** `ci.sh build-test --fresh P...`. (From the 13j E6 self-review,
  2026-12-14.)
- [ ] **E15.** `tools/ci/run.py` excludes the `long` label on linux-gcc and linux-asan;
  with `m1_sim_week` under a minute on all three, decide whether it still should. (From
  the 12g sim-week time self-review, 2026-12-21.)
- [ ] **E16.** `ci.sh build-test linux-clang` took 1770 s, near the outer tier's budget on
  its own (linux-gcc 1028 s): find what makes clang's build twice as slow and shrink it.
  (From the 13j T4 interposition self-review, 2026-12-14.)
  - [ ] Found (2026-12-24), not shrunk: linux-clang is RelWithDebInfo (`-O2 -g`),
    linux-gcc Debug at `-Og -g`; the compiler is not the cause. One compile alone, at a
    load of 5 to 16: `http_test.cpp` 88 s at `-O2`, 60 s at `-Og`, 40 s at `-O1`;
    `tls/tests/connection_test.cpp` 126 s and 64 s at `-O2` and `-Og`. The whole tree is
    1.64 times linux-gcc's CPU (`tools/ci/cost.py estimate`, 23,250 against 14,014 CPU-s).
    Left as it is (the lead, 2026-12-24): the preset is a developer's and the last line's
    only optimized compile of the libraries on x86-64. Its stage now builds the
    libraries' own tests alone: 14,915 CPU-s, not 23,351 (E28, "The last line is one cold
    run").
- [ ] **E25.** `run.py select FILE...`: what a change selects in each tier (components,
  tests, targets), and `--base REV` for a tier run; and `tools/perf/floor.py TARGET...`:
  the cold CPU-seconds of a set of targets from `.ninja_log`, against a budget. (From the
  F-outer self-review, 2026-12-23.)
- [ ] **E26.** deps' tool tests run from a ledger like the presets' tests: at about 165 s
  deps was most of a change-scoped outer run (203 s and 229 s); E23 (side by side, 131 s
  to 18 s on the PC) came after: measure again before building the ledger. Also:
  `tidy_base` and `record_tidy_base` become `change_base` and `record_change_base`;
  `inner()` uses `tests_under`; `status` counts the stages that run every time as the
  others. (From the F-outer self-review, 2026-12-23.)
- [ ] **E27.** For the owner (the hooks are theirs): `tools/hooks/no_shell_edits.py`
  refused a shell write under `build/` (a local ledger, `build/ci-state/runs.json`),
  which the working rules allow. (From the F-outer self-review, 2026-12-23.) It misses `cp`
  and `mv` onto a source file, by which a patch script's result got in, and refuses a
  redirect to a scratch folder that starts with a shell variable. (From the blue-edge
  self-review, 2026-12-24.)
- [ ] **E29.** `check.py gate quic` runs the 44 `quic_runner_*` interop cases serially on
  linux-gcc: 677 s of the gate's 22 min 40 s (rebind cases 35 to 42 s each). Run them in
  parallel (ctest `-j`, each case its own ports), or leave them to outer and the last
  line unless the packet path changed. (11 http3 batch, 2026-12-25.)
- [ ] **E64.** `check.py test NAME` does not build what the test's ctest fixtures run:
  with `wav_record` not built, `check.py test wav_meter_runs -p linux-clang` fails each
  time ("Unable to find build dependency", then "Failed test dependencies"), and the same
  test passes in a gate, which builds the whole component. `fat_card_runs` has the same
  shape. ctest adds the fixture's test by itself; `test_build_targets` has to add its
  targets, from the properties FIXTURES_REQUIRED and FIXTURES_SETUP. (From the
  self-review of `errors-and-models`, 2026-12-24.)
- [ ] **E65.** One command settles every generated file of a merge and stages it: `PLAN.md`,
  `libraries/USAGE.md`, `platforms/support/`, the indexes. Today it is four tools in two or
  three calls, at nearly every merge of both leads and their workers. (From the same
  self-review and the PC lead, 2026-12-24.)
- [ ] **E66.** `rewrap.py --all FILE` refills every long paragraph, and leaves a README's
  field lines (`Untrusted input:`, `Footprint gate:`) on one line, as the release check reads
  them. With G5 and G23. (From the same self-review.)
- [ ] **E70.** `footprint.py diff` names alignment as such: a kernel image's `.text` moves in
  steps of 2,048 bytes, so 96 bytes of symbols read as 2,048. (From the same self-review.)
- [ ] **E72.** `check.py gate` and `precheck` refuse a file that git ignores inside a
  component's directory, by name and with the ignoring line: 14 test certificates (`*.pem`)
  were never committed, so every gate passed in the worker's tree and two tests failed in
  every other. (From the merge of 12m batch 6, 2026-12-24.)
- [ ] **E73.** `check.py gate` compiles each public header of a component alone, on both
  compilers: `own_certificate.hpp` did not, and only an example showed it. (From the security
  calls' self-review, 2026-12-24, as the next two.)
- [ ] **E80.** `footprint.py diff` says that the base has no such target before it builds the
  base. (From the 12m machine self-review, 2026-12-25.)
- [ ] **E76.** `mutate.py --since REV --why` puts the reason before each entry (the entry,
  its function, the file's scope, a build file) and `--reasons entry,function` chooses by
  it: 196 entries were named after a batch, and 12 of them could have a new verdict. (From
  the buses' self-review, 2026-12-24, as the next two.)
- [ ] **E77.** `mutate.py --only new` that finds no uncommitted entry says that it ran
  nothing, names `--only branch`, and does not end with 0.
- [ ] **E78.** `tools/probe.py` runs a scratch file of a cross preset in QEMU with a given
  amount of memory. Compiling it for one (`-p qemu-cortex-m`) and the sizes of named types
  (`--sizeof`) are there.
- [ ] **E79.** `move_entries.py` also moves the entries that name members of a class that is
  no template, and says which entries it left: those of the register models were moved by
  hand. (From the device drivers' steps 1 and 2, 2026-12-24.)

Done:

- [x] E71. check.py precheck takes the compiler-contract: (done: plan/done/tools.md)
  - [ ] `theme`'s CMake file still has an object target that is never built, only to satisfy
    the old check: it can go.

- [x] E28 (F-outer; E21 in its commits). (done: plan/done/tools.md)
  - [x] Outer fills its remaining budget with dependents (decided by the lead, 2026-12-23, from the... (done: plan/done/tools.md)
    - [ ] Measure the margin loaded (the item's "measure it loaded"; needs the build
      slot): a cold outer run after a `failure.hpp` comment, `CCACHE_DISABLE=1`, under
      `tools/perf/lock.py` beside a `check.py build -p linux-clang` load: `tools/ci.sh
      outer`; it must end inside 1,200 s, and its `linux-gcc-dependents` line's predicted
      against actual round times say whether 1.5 holds. Then a tree-wide one (a comment in
      `cmake/vtr.cmake`).
    - [ ] Predictions take a ccache hit's cold cost from the tree's mean compile (10.4 s
      on linux-gcc, 376 of its 1,335 compiles last recorded as hits): a per-command
      record of the longest time each command took (`build/ci-state/`) would price them
      from their own history.
  - [x] Outer's deps runs the tool tests a change reaches (2026-12-24; tools/ci/unit_tests.py... (done: plan/done/tools.md)
    - [ ] The 25 unseen readers: a test that runs git, a shell or a compiler on a fixture
      tree in the checkout's name (most start `git` with `cwd=ROOT` to read the merge
      base) would be selectable if it ran them on its fixture's path.
  - [ ] A component with no test defined under it (a hal driver tested from elsewhere)
    builds nothing in outer: its compile is the last line's.
  - [ ] **The last line is one cold run inside 3,600 s with every compiler and preset
    present** (the lead, 2026-12-24: not several runs, which would be the multi-hour
    testing the owner removed). Its scopes and levers below are built; with them the
    estimate is still about three times the budget, and the cut below, which the lead
    chose, gives every stage after linux-gcc a share of what is left. Before the
    scopes, the floor of every stage's whole selection, from `tools/ci/cost.py
    estimate` on main's trees (2026-12-24; each build step priced
    from its `.ninja_log`, a ccache hit at linux-gcc's time for its source times the
    trees' ratio; tests at `CTestCostData.txt`; wall = CPU / 8): build CPU-s, build s,
    test s:

    Its whole text: [plan/adhoc/last-line-budget.md](../adhoc/last-line-budget.md).
    - [x] fuzz builds its 74 fuzz targets alone, not the tree: (done: plan/done/tools.md)
    - [ ] linux-clang builds at `-O2` (RelWithDebInfo), linux-gcc at `-Og` (E16): one
      compile alone under a load of 5 to 16 took 88 s at `-O2`, 60 s at `-Og` and 40 s at
      `-O1` (`http_test.cpp`), 126 s and 64 s at `-O2` and `-Og`
      (`tls/tests/connection_test.cpp`). A last-line clang preset at `-Og` would save
      about 1,000 to 1,400 s; not done: a preset a developer uses is not changed to fit a
      tier, and the last line is the only run that compiles the whole tree optimized on
      x86-64, where optimizer-dependent defects show.
    - [x] Only linux-gcc builds and tests the whole tree; every other preset tests what differs there and... (done: plan/done/tools.md)
    - [x] The full tidy analyzes each source once, from its first compile command (one_variant_db in... (done: plan/done/tools.md)
    - [x] The cut that keeps every compiler and preset present (the lead, 2026-12-24, from Claude's... (done: plan/done/tools.md)
      - [x] Tidy, fuzz and the tree stages run on their shares too (the lead, 2026-12-24): (done: plan/done/tools.md)
        - [ ] Tidy's and standalone's units have no recorded seconds, so they are not
          predicted as the presets' groups are: the units running when a share ends are
          stopped and count as not reached, their work lost. Recording each unit's
          seconds in its ledger entry would let them be chosen to fit.
        - [ ] A tree stage (release, packages, boot-netns) is one unit: a share shorter
          than its run leaves it not finished at every last line until the weights
          give it enough.
      - [ ] The weights are the proposal's, not fitted: the first cold last line's stage
        times (`build/ci-logs/`) should set them. A `cost.py plan --tier last-line` that
        prints each stage's share and predicted fit, and a per-preset longest-tests
        report, would show it before a run. (From the tiers self-review, 2026-12-24.)
      - [ ] `stage_shared` near-copies `stage_dependents`'s round loop, which made seven
        mutation entries stale through duplicated lines: one shared loop, with `AHEAD`
        folded into the deadline. (From the tiers self-review, 2026-12-24.)
      - [ ] Not run cold on the tree (the batch had no build slot): only the fixture
        tests show the shares; the first last line is its first real run.
    - [ ] Unity builds (`CMAKE_UNITY_BUILD`) cut the repeated header parsing that
      dominates these compiles; unmeasured, and the probe build failed on file-local
      names in charconv, http, web, x509, http3, hyperv, the netstack test variants, the
      hello-web twins and m1_sim_https. A source batch: rename those names, then measure.
    - [ ] Stages side by side: only those not bound by the CPU gain (the QEMU tests wait
      on guests), perhaps −300 s; unmeasured.
    - [x] fmath_test takes 552 s under qemu-user (linux-aarch64), a test over a minute: (done: plan/done/tools.md)
    - [ ] Measure with the build slot, `CCACHE_DISABLE=1`, under `tools/perf/lock.py`:
      `cmake --preset linux-asan -B build/asan-cold && time ninja -C build/asan-cold`
      its time and `build/asan-cold/.ninja_log` replace the asan row's ratio.
  - [ ] The `m1_sim_props` labels have no mutation: the oracle needs a fresh configure
    (a configured tree's tests name their built program).
- [x] E4. The two ci.sh deps tool tests that failed under load no longer depend on how fast the... (done: plan/done/tools.md)
  - [ ] The dashboard cases ran on Windows' headless Chromium shell only (1208, through
    a relay: the PC has no Linux one). Run them once where Playwright's Linux shell is
    installed; `ci.sh deps` does that, and on the PC it skips them.
- [ ] **E61.** `ci.sh`'s `linux-gcc-changed` reads the components and their tests from the
  linux-gcc configure as it is (`Change` and `stage_changed`, `tools/ci/run.py`), and
  configures only afterwards, in `stage_preset`, which then takes the old names alone. A
  whole tier runs `regenerate` first, so it is right there. `outer --only
  linux-gcc-changed` in a tree configured before a merge would leave the new tests out and
  still record its base; `status outer`, which configures nothing, could call the stage
  done. From reading, not reproduced. (B27's defect; the Windows PC's tools batch 12,
  2026-12-24.)
- [ ] **E62.** No tier builds or tests a Windows backend, and what the outer tier says of
  one is wrong. `tools/ci/run.py` names no windows-clang; for a branch that changes
  `hal/windows/iocp` alone, `stage_changed` ends `clean` with "no test is defined there;
  the last line's linux-gcc builds them", which it does not: their tests are
  windows-clang's. It says that, or runs them where the toolchain is. From reading, not
  run. (The Windows PC's C62, 2026-12-24.)
- [ ] **E63.** `ci.sh deps` configures each preset whose toolchain is there, into a scratch
  directory, when a CMake file changed (linux-aarch64 takes 9 s). An example for an x86-64
  board (49b8c35ee, 2026-12-24) stopped linux-aarch64 from configuring at all, and no
  gate, outer tier or merge check saw it until a round asked for that preset by name. (The PC lead, 2026-12-24.)
