# Tools: N. Other tools

## N. Other tools

*79 done: [in full](../done/tools.md).*

- [ ] **N179.** `footprint.py table PLATFORM --check` says when a README's size table is
  not that of the programs built, and `campaign.py` prints the machine's load with its
  inputs a second: a fuzz target that gave 216 inputs in 60 s gave 11,323 in 20 s on
  another day, and nothing said why. (From the self-review of typing to a Pico 2,
  2026-12-28.)
- [ ] **N180.** Two findings of a worker about the gate (2026-12-28).
  - [x] The lint step keeps to CMAKE_BUILD_PARALLEL_LEVEL: (done: plan/done/tools.md)
  - [x] check.py warm says under each preset how many of its build steps were of other components... (done: plan/done/tools.md)
  - [ ] `mutate.py` compiles its mutants four at a time whatever the limit is
    (`tools/mutate/compile.py`, `JOBS`), and `tools/ci/unit_tests.py` runs up to its own
    number of tests.
- [ ] **N181.** Found while building tools batch 28 (2026-12-28).
  - [ ] `mutate.py --check-spec` refuses a right `filter` when a test's cases are in a
    header that it includes and its `.cpp` has one of its own: `test_problems`
    (`tools/mutate/spec.py`) reads the `.cpp` alone. Seen with a case added to
    `wide_text32_test.cpp`, whose others are in `wide_text_tests.hpp` under a macro's
    name. Without one in the `.cpp` such a filter is not checked at all.
  - [ ] Of two entries that are the same word for word, only the last gets the verdict of
    a run (`wanted` in `last_verdicts`, `tools/mutate/unproven.py`): the gate then says
    that the other never ran. `--check-spec` could refuse the second. (By reading.)
- [x] N182. One command for a finished feature's tests, ten minutes at most, three of them mutations... (done: plan/done/tools.md)
  - [ ] No run yet on a finished feature of a library: the first ones show whether the
    time is enough for a header that many include.
  - [ ] A chain of checks in one job stops when one of them is killed: after a gate that
    the lead had stopped, the next one started. (From the damaged cards' self-review,
    2026-12-28.)
  - [ ] After five to ten features, `done.jsonl` is read once: which ran over, what was
    left out, and whether a later run found something there. (From the self-review of
    `check.py done`, 2026-12-28.)
- [ ] **N183.** `merge.py check` skips the tool tests that a commit passed on the same
  files: they are 110 to 125 s of its two minutes, also for a merge of text. (From the
  self-review of `check.py done`, 2026-12-28.)
- [x] N176. The gate's step users runs the lists that are cheap (23 tests, 16 s) and prints the others... (done: plan/done/tools.md)
  - [ ] A list on a preset that is not configured here has no price, so it is named and
    not run: the images' presets in a worktree that never built one.
  - [ ] A program that may ask a name server is run only when it stands in the list of
    those that were read (`ASK_NOBODY`): a new one is named and not run.
- [ ] **N177.** `check.py test` and the gate say when a test's time on linux-gcc, times
  what the standalone build takes for others, is over its limit: `crypto_vault_runs` took
  14 s there and ran out of 60 s in the closing gate.
  - [x] A [note] of both names such tests, with their time and limit (tools/standalone_late.py; tools... (done: plan/done/tools.md)
  - [ ] The other of the two is not named: `dwc2_root_watch_test` took 18.5 s of 120 on
    linux-gcc, and over 6 times as long there. A factor of 7 names both, and 35 others.
    Claude's reading, with its author's: give the two a smaller size or a `TIMEOUT`; if
    the note has named nothing useful by the next upkeep pass, take it out.
- [ ] **N178.** `tools/usage` lists the `co_await`s of a guide's example, each with the
  names that are read before it and used after it. The verdict is a person's.
- [x] N175. check.py test NAME --stack 256K runs a test's program with a small stack, which shows... (done: plan/done/tools.md)
  - [ ] `drive_bad_days_exfat_test` on linux-gcc ends with SIGSEGV at 256K and passes at
    512K; on linux-clang it passes at 256K. What nests there is not looked at (`drive`'s).
- [ ] **N171.** A tool that counts an image's calls of a runtime function for each
  request, by return address and size: `memcpy`, `memset` and `memcmp` first. 12k's item 3
  needed it, and wrote it by hand: a runtime that counts into a hash table, which QEMU's
  monitor saves (`pmemsave`) before and after 4 s of `wrk`, and a script that names the
  callers with the image's symbols. It found that `format_decimal` filled nothing, 30
  times a request, which no profile had shown. (A worker's wish, 2026-12-28.)
  - [ ] `insn.py` and `collect.py --ab` end with a line of the number of rows, the median
    and the two extremes by name: a cut output lost its first rows, and a wrong sentence
    was written from the rest.
- [ ] **N170.** From the self-review of a secret that a program keeps (2026-12-28).
  - [x] The gate of a component whose public header changed compiles its users on linux-gcc and runs... (done: plan/done/tools.md)
  - [ ] All users of a header that most of the tree includes: 2036 sources use `core`'s,
    at about 3 seconds of one job each. The step counts what it left out and names the
    command; the last line builds them.
  - [x] It says which `vtr` headers and namespaces a public header newly brings.
  - [x] `mutate.py` names the case that skips in an oracle and proposes a `filter`, before
    it compiles the mutants (tools batch 27, 2026-12-28).
  - [x] 41 entries that had been run from a list in the scratchpad counted as "never ran" at the gate: (done: plan/done/tools.md)
  - [x] check.py test NAME -p A,B runs two presets at a time (tools/preset_runs.py; tools batch 28... (done: plan/done/tools.md)
  - [ ] Nothing is gained where the work fills the jobs already: `json`'s 41 short tests
    took 16 to 17 s on both presets, side by side or in turn (3 jobs). With 7 jobs
    or fewer a build of over 3 steps for each job of half of them (over 3 with 3 jobs)
    takes them all, so two such builds go one after the other.
  - [x] `check_release.py` given a component's name refuses with `check.py precheck NAME`
    (tools batch 27, 2026-12-28).
- [ ] **N169.** A check that notices LLVM #230940, where Clang for Windows loses a value
  on its way out of a `try` and a destructor may act twice
  (`bug-reports/clang/003-value-lost-between-exception-pads/`). (The PC's lead asked for
  it, 2026-12-28.)
  - [x] Looked for once by hand, with a pass over the optimized code (find_lost_values.cpp there): (done: plan/done/tools.md)
  - [ ] The other 6 did not compile alone: three tests of `crypto` that were renamed
    meanwhile, and `audio_effect_windows_night_install.cpp`, `tls`' `interop_peer.cpp` and
    `contour_dll.cpp`, whose generated files were not built.
  - [ ] The pass in a build of windows-clang, as a check: `catch_on_stack.cpp` in
    `cmake/toolchains/` is loaded there already.
  - [ ] A contract test with the report's `example.cpp` that fails when a new Clang gets
    it right, so that nobody goes on looking for it.
- [ ] **N165.** From the self-review of tools batch 25 (2026-12-27). At a load above 20
  `check.py precheck` takes 86 to 127 s, and that is when it is used.
  - [x] It checks the usage guides in the process of its release check when that one runs, since each... (done: plan/done/tools.md)
  - [x] What the 18 to 20 s of the release check were: (done: plan/done/tools.md)
  - [ ] `tools/more_seeds.py` counts how often the loop is reached, and proposes a number
    of seeds: `fat_crash_test.cpp`'s takes 5 s a seed, since it is run once for each cut.
  - [x] `mutate.py --check-spec` prints stale entries whole, the first 20 of a run, and
    `check.py lint` shows 60 lines of that, not 15. (Tools batch 26, 2026-12-28.)
- [ ] **N164.** What tools batch 25 found beside its items (2026-12-27).
  - [x] Five unused imports went, from examples/web-app/tests/soak_test.py... (done: plan/done/tools.md)
  - [x] `hal/barrier/tests/asm_check.py` looks for headers with `rglob`, which follows no
    link. (Tools batch 26, 2026-12-28.)
  - [ ] GCC 14 ends with an internal error on a copy of
    `libraries/io/simulation/tests/contracts_test.cpp` that has a `#line` with the
    source's name before its first line, and compiles the copy without it, so
    `tools/more_seeds.py` writes none.
- [ ] **N163.** From the self-review of a test that finds its seed (2026-12-27).
  - [x] A check.py gate whose tests passed counts the branch's mutation entries that were killed at... (done: plan/done/tools.md)
  - [ ] `tools/traces.py --base REV`: builds the simulated tests at REV and here, runs
    both with `VTR_TRACE_OUT`, and prints "N worlds in M programs, K programs differ",
    each with how many of its worlds. A program that differs from itself from one start to
    the next is named as that. It was a scratch script of 40 lines and 18 minutes with 8
    jobs; it is the proof for any change to the simulator, the executor or a clock.
    - [ ] First the simulator has to write its traces: no commit has `VTR_TRACE_OUT`,
      which was in the scratch copy alone (looked for on 2026-12-28, tools batch 26). A
      REV from before it is built with the change on top, or refused with that sentence;
      `tools/build_at.py` builds a past revision's binaries as they are.
  - [x] tools/more_seeds.py FILE:LINE --seeds 300 runs a test's loop over seeds in a changed copy, each... (done: plan/done/tools.md)
  - [x] `check.py gate testing`, and `precheck`, say what tests a tool of that name: its
    tests, on windows-clang too, the tool tests of its name, and `affected-tests` of its
    headers. (Tools batch 25, 2026-12-27.)
- [ ] **N159.** A test sees the same settings however it is run. `check.py test NAME` sets
  `PYTHONUNBUFFERED` for it; `--repeat`, ctest and `ci.sh` do not. `fridge_first_runs`
  failed under the first alone, each time, and passed 4 of 4 with `--repeat`, which
  looked like a flake. Python's own web server had said one line more; `example_net.py`
  is repaired. (A check round, 2026-12-27.)
  - [x] `check.py test`, `--repeat` and the gate start a test by one function,
    `check.run_test`, with the same environment and a temporary directory of its own; and
    `run_example.py` keeps the variable from the program that it compares.
  - [ ] `ci.sh` and ctest by hand: `tools/ci/run.py` and `CMakePresets.json` (the Linux
    lead's; `plan/briefs/windows-pc-notes.md` says what is needed).
- [ ] **N64.** The text of a PDF, by page, for research from primary sources: nothing on the
  PC reads one, and a worker wrote 120 lines to throw away. (From the blue-edge self-review,
  2026-12-24.)
- [ ] **N63.** Who switches over an enumeration: from a type to the files that name its
  values, with those marked that `plan/claims.md` gives to somebody else. A new enumerator
  held up a finished merge, since it forced a line in two claimed files.
- [ ] **N61.** A check that no coroutine frame of the tree is 16 KB or larger with Clang.
  The names over it today go in a list of exceptions that may only shrink: 27 of vtr's own
  outside the tests (107 are 4 KB or more, 65 are 8 KB, 19 are 32 KB). Reading the DWARF
  of the 302 linux-clang binaries with `frames.py list` took 52 s in three jobs (120 s of
  CPU, the Windows PC). It needs a built linux-clang tree, so it would run after that
  build in the outer tier, over the binaries that were linked again; the tier is
  `tools/ci/`, the Linux lead's. A component's own `frames.json` stays the tighter bound.
  (From the dhcp-frames self-review, 2026-12-24.)
- [ ] **N7.** `frames.py` fixes: `list` diagnoses detected but unclassified coroutine
  DWARF names (GCC's selected simulated observer frames were dropped by name handling,
  while raw DWARF kept four exact names and offsets of byte size 0xa8; an empty filtered
  result must tell no matching frames from unclassified names, keeping the raw evidence);
  `list` prints the full demangled name its spec `pattern` matches, or the pattern
  matches what `list` prints; `list` applies a budget's `exclude`; `check` warns when one
  callee's frame is nested more than once in a caller's; specs cover several binaries.
  (From the selected exchange-source self-review, 2026-12-21; also 12g T1
  boundary-chain, 2026-12-21; 11b held-response, 2026-12-21; http frames, 2026-12-13;
  12d web coroutine handlers, 2026-12-14.)
- [ ] **N8.** `split_header.py`: `--try` (after the split, in a temporary copy, compile
  the header's test sources and report what moved and the line counts); reuse `cxx`'s
  declaration scan (six scanner bugs came from its own); move named types to another
  public header with the export include and the entries that follow; a kernels mode
  (refused `constexpr` bodies to a `detail/<file>_kernels.hpp` included first) only if
  more headers are like fmath. A `constexpr` function the rest of the header uses stays in
  place (fmath.hpp would stay over the limit), and members of non-template classes move
  to `detail/` with `--members` (2cb0cc163) but to `src/` only by hand. (From the 13h
  split-tooling self-review, 2026-12-14; also 13h driver-splits, 2026-12-14;
  upkeep-after-HTTP, 2026-12-21.)
- [ ] **N9.** Callers found without a tree build: `check.py users NAME` (callers of a type
  grouped by component), a script listing a function's call sites; a family conversion's
  caller census asks for it first. (From the 13j E8 redesign-core self-review,
  2026-12-14; also 13j E8 Streams and Packet devices, 2026-12-14.)
- [ ] **N10.** A scan listing every test that reads an allocator's counters, run before
  changes to `coro` or the allocators. (From the 13j E7 elision self-review, 2026-12-14.)
- [ ] **N11.** Review helpers: tools/review_rows.py REPORT (each row of a review table
  with the current text at its cited lines, so rows a later merge fixed show at once;
  13h A2 areas 05 and 07 had 8 of 18 rows already fixed, found one at a time), and a
  `--rebase` mode for review repro patches (reapply onto main, regenerate). (From the
  workers' self-reviews, 2026-12-13; also the core/arena adversarial review's
  self-review, 2026-12-17.)
- [ ] **N12.** Research tools: tools/research/fetch.py (files at a pinned revision, with a
  manifest), tools/research/pdf_text.py (columns kept apart; `pdftotext` interleaved a
  paper's two columns into a wrong section number), tools/research/cite_check.py (each
  `file:line` cited from another project checked against a checkout at its pinned commit;
  two documents had citations written from notes, both wrong),
  tools/research/repo_facts.py (one line per repository: canonical name, licence with the
  LICENSE file as fallback, last release, last commit, on GitHub, GitLab and Codeberg),
  and tools/rfc.py RFC SECTION (one section quoted verbatim; a second fetch was needed for
  RFC 9110 9.3.6; done with N76: `tools/compliance/rfc.py NUMBER --section N`). (From the
  three research self-reviews, 2026-12-13; also 12f decision-0106, 2026-12-14; test-suites
  research, 2026-12-22.)
- [ ] **N13.** Trace and page probes: a tools/web/probe_page.py that serves a hosted
  binary, requests a failing route and prints its error page's trace (rebuilt by hand
  several times); `trace_names.py --dump`, a table decoded into its rows with each row's
  class; the clone-suffix stripping moved into `tools/image-builder/trace_names.py`.
  (From the hosted frame-names self-review, 2026-12-16; also 12g names and async frames,
  2026-12-15.)
- [ ] **N14.** tools/unwind/show_frame.py: one function's prologue with its decoded exidx
  or CFI. (From the 13j E5 self-review, 2026-12-13.)
- [ ] **N15.** The two GPIO asm-check scripts (`hal/bcm2835/tests/gpio_asm_check.py`,
  `hal/rp1/tests/rp1_gpio_asm_check.py`) become one parameterized tool. (From the RP1 GPIO
  self-review, 2026-12-13.)
- [ ] **N16.** One shared merge-base helper (tools/gitbase.py) for `mutate.py`,
  `rewrap.py` and `ci.sh`, which each compute it today. (From the --only branch
  self-review, 2026-12-15.)
- [ ] **N17.** A probe-coverage listing: which libraries `tests/freestanding/`
  instantiates. (From the one-tls-server self-review, 2026-12-22.)
- [ ] **N18.** The test harness prints both sides of a `CHECK_EQ` on a vector of strings.
  (From the mDNS address-line self-review, 2026-12-16.)
- [ ] **N19.** A host test of `tests/freestanding/charconv_cases.py`'s layout against
  `std::to_chars` (the generator lost "-0"'s sign; only QEMU caught it). (From the
  charconv CCV fixes self-review, 2026-12-15.)
- [ ] **N20.** A script that prints a log template's width on the console, with the prefix
  and its fields at their widest. (From the mDNS address-line self-review, 2026-12-16.)
- [ ] **N23.** `tools/sizes.py TYPE... [-p PRESET]` prints `sizeof` and coroutine frame
  sizes for a README's "Limits and frames", found by hand. (12l usage7, 2026-12-25; what
  an example links, asked for with it, is what `probe.py EXAMPLE` prints.) With
  `--base REV`, the members with offset and size before and after: where a class grew was
  found by guessing. (12m's names on every network, 2026-12-26.)
- [ ] **N24.** `tools/usage/flood.py CMD --clients 200 --hello BYTES`: the `ulimit -n 64`
  exhaustion check of a server example in three lines; and `usage.py status` shows the
  `numbers` count as a warning column, at the first status run. (12l usage8, 2026-12-25.)
- [ ] **N25.** `usage.py held NAME` prints the "Held by the release check:" lines from
  `ratchet.json`; `run_example.py --write` keeps `...` lines (three `.out` files written
  by hand); `frames.py chain BIN FUNC` prints the deepest frame total of one call, elided
  callees named. (12l usage9, 2026-12-25.)
- [ ] **N26.** `usage.py lines NAME` checks that each `path:line` cell of a guide exists
  and lands near the word its row quotes (14 checked by hand); `rewrap.py` leaves text
  inside backticks alone (it collapsed a quoted double space); `frames.py` lists GCC's
  coroutine frames of a member such as `station::stream`. (12l usage10, 2026-12-25.)
- [ ] **N27.** A hook refusing a pipe before `&&` in a command that commits (`check |
  grep && git commit` tests grep's status; a worker did it once against the written
  rule). Hooks are the owner's to change: ask first. (12g defects, 2026-12-25.)
- [ ] **N22.** `check.py precheck` builds `vtr/web-app/all` when a web-host common header
  changed, and `commit_checks.py` notes a changed library with no precheck passed since;
  `gate --only lint` reuses a tidy of the same files at the same tree. (12g alog3: the
  web-app build, a 32-bit build and eight repeated 4-minute tidies, 2026-12-25.)
- [ ] **N21.** `tools/consumers.py HEADER`: the targets that include a header, per preset,
  so a host-header change builds them all; and `--output PATTERN`, an old output line
  grepped across the twins, `.py` tests, `tools/` drivers, QEMU scripts' anchored regexes
  (matched against the new line, since they hold no plain text), `.out` files and
  `USAGE.md` blocks. A changed host header broke the web app's UEFI images for hours, and
  console changes broke script tests one at a time. (12g async log, 2026-12-24.) Done of
  it: `check.py includers` names the targets, and `tools/sweep.py HEADER -p PRESET` checks
  the syntax of the sources (12m a-program-is-its-tasks, 2026-12-25).
- [ ] **N136.** Choosing and probing by command. (Self-review of the web server at home,
  2026-12-26.)
  - [x] mutate.py --since REV --list names the reasons for which each entry was selected, with the... (done: plan/done/tools.md)
  - [x] `campaign.py` answers "too few inputs" as its result, not "clean", after a run
    that tried 77: under 1,000 beside its seeds, or under 10 a second. (The same.)
  - [x] `probe.py --like TARGET -p PRESET` compiles and links a scratch source as an
    existing program of that preset is: on windows-clang a probe of
    `vtr/net/system_network.hpp` finds Linux's header first.
  - [x] `check.py precheck` notes a changed library that images link when no footprint diff
    was made since (`tools/footprint_due.py`; a diff of an image without it does not count).
  - [x] source_lint.py: (done: plan/done/tools.md)
  - [x] `mutate.py`'s warning about changed files names only those that an oracle of the run
    reads (`tools/mutate/changed.py`), and counts the others. What cannot be told, a test that
    is not built, is still named. (Self-review of tools batch 18, 2026-12-26; tools batch 20.)
  - [ ] `tools/ci/deps_passed.py` (the Linux lead's): a pass is lost when origin/main moves
    while `ci.sh deps` runs, and the text says "files changed while it ran". Say what moved,
    and keep the pass when the merge base is the same. (The same.)
  - [x] `tools/browser/look.py --both-letters` takes each picture in Windows' letters and in
    those of GitHub's runner: words cut off in the wider ones were found only after the mutations.
    (Self-review of the theme studio's rough spots, 2026-12-26.)
  - [x] The gate's estimate counts the processors that it may use (`taskset`,
    `VTR_TIDY_JOBS`): it said 11 min 33 s for 21 min 46 s, and noted 32 jobs where it had
    4. Near the limit it names the component that weighs most and can go first. (The same.)
  - [ ] That same gate would be priced at 15 min 7 s today, up to 22 min 49 s: nine in ten
    of the first times that the checkouts keep are older than the note of their jobs, and
    are taken as they are. It mends itself as they are replaced.
  - [x] tools/registry.py: (done: plan/done/tools.md)
  - [x] `check.py list --users NAME`: the tests of the twins, hosts and images that a
    component is in, as commands to run before its gate, which runs only its own: a worker
    had missed `m1_sim_hyperv_host`. (The lead, 2026-12-27.)
  - [x] `frames.py try TARGET --copy FILE[=HEADER]`: a program's frames with a changed
    copy of a header, beside those of the tree. (Self-review of the password, 2026-12-26.)
  - [x] `winvm.py link TARGET` links an example for the test machine alone, where it may
    listen beyond loopback, and writes only into its own folder. (The same.)
  - [ ] No program of `winvm.py link` has run in the machine yet: that its guard lets it
    through there was seen only on another computer, given that computer's name and maker.
    With it a small windows-clang test that runs `only_here.cpp`, which nothing in the tree
    does. (Self-review of tools batch 19, 2026-12-27.)
  - [x] `check.py gate` stops at once, naming the files, when git has unmerged ones: a gate
    chained behind a merge ran on conflict markers. (Self-review of raster, 2026-12-27.)
  - [x] rewrap.py --fix leaves out what plan.py write, indexes.py write and the other generators make... (done: plan/done/tools.md)
- [x] N135. Small ones for gates. (done: plan/done/tools.md)
  - [ ] A gate that refuses by its price and names its parts can run them one after the
    other with one `deps` and one lint (about 4 minutes). (12m's names, 2026-12-26.)
- [ ] **N133.** The windows-clang tidy of a source that embeds a build product
  (`audio_effect_windows_night_install.cpp`, `night.dll`) builds it first: it failed the
  lint step of a tree in which the DLL was never built. (The drives' follow-up,
  2026-12-26.)
  - [x] `check.py lint` and the gate: what a source names by `#embed` and does not have
    beside it is built from the unit's `--embed-dir` (`night.dll`: 109 s, once).
  - [ ] `ci.sh tidy` (`tools/ci/run.py`) has a tidy of its own, which builds nothing.
- [ ] **N154.** From the self-review of a device's program on a desk (2026-12-27).
  - [x] After a crash of the machine, tools/half_written.py [--delete] finds what a build left half written: (done: plan/done/tools.md)
  - [x] check.py gate prices the tests of a component that never ran on a preset from its tests on other... (done: plan/done/tools.md)
  - [x] `check.py test` shows the last output of a script test that timed out: a script's
    print was held back in its buffer, and lost when ctest ended it.
  - [x] `merge.py builds` says which worktrees' build folders can go, since their
    self-review is merged, and deletes them by name; `check.py` warns under 40 GB of free
    space. 91 worktrees held 187 GB, and the disk ran full.
  - [x] No tool's search of the tree follows a link: (done: plan/done/tools.md)
  - [x] `commit_checks.py`, and `merge.py check` with it, ends a tool test that takes ten
    times its usual time, and names it with what it was doing (`tools/tool_tests.py`;
    nobody was told for those 80 minutes).
  - [ ] `ci.sh deps` runs `tools/ci/unit_tests.py` without that limit.
- [ ] **N150.** From the self-review of what a search of the network costs an image
  (2026-12-27).
  - [x] `footprint.py diff OLD NEW --symbols --part NAME=REGEX` says what one saved image
    costs over another, by parts. The comparison of two files was there already; the parts
    were four scratch scripts.
  - [x] `footprint.py repeats IMAGE`: symbols grouped by their name without template
    arguments, with count, sum and largest.
  - [x] `rewrap.py` (tools batch 22 did this) leaves "Usage guide unchanged:" at the start
    of its line, where the release check looks for it.
- [ ] **N148.** From the self-review of a drive's smaller erase (2026-12-27).
  - [x] size_table.py COMPONENT --alike names the rows of sizes.json whose code differs by less than 1 %... (done: plan/done/tools.md)
  - [ ] An `any_drive` links about 29 KB of another call's steps (105,272 and 105,288
    bytes by hand). No `sizes.json` has it, so `--alike` cannot show it: its rows first.
  - [x] `check.py precheck` says that it ran no clang-tidy, and what does (tools batch
    22).
  - [x] `frames.py budget` refuses a key that ends in `-async` already.
- [ ] **N147.** A build folder that exists follows its preset. When a preset gains or changes
  a cache variable, ninja's regeneration keeps the old value, and `check.py` and `ci.sh`
  build and pass in a configuration that `main` does not have: `VTR_ASYNC_FRAMES` stayed
  OFF in `linux-gcc`, `linux-clang` and `linux-asan` of three worktrees (2026-12-27).
  - [x] check.py's ensure_configured compares what the preset gives, inherited and included values too... (done: plan/done/tools.md)
  - [ ] `ci.sh` and `tools/ci/run.py` (the Linux lead's) do not. A stage that builds runs
    `cmake --preset` each time and is right. What takes a folder as it is: `run.py`'s
    tidy stage (`if configured(preset)`: `--target build.ninja` alone), and `ci.sh`'s
    `[ -f build/... ] || cmake --preset` in the release, compliance and tidy stages. Each
    can ask `check.ensure_configured(preset)`; `run.py` imports `check` there already.
  - [ ] What only reads a build folder says nothing of an old one: `check.py list`,
    `includers`, `affected-tests`, `sweep.py --alone` and `commit_checks.py`'s compile of
    new mutants. Each builds nothing and passes no test.
- [ ] **N145.** From the self-review of tools batch 21 (2026-12-27).
  - [x] `commit_checks.py --commit FILE --amend [PATH...]` makes the last commit again:
    its own subject is no longer refused, all that it then holds is checked, and one that
    `origin/main` has is refused.
  - [ ] It runs the tests of the direct importers of a changed Python tool too, or names
    them when they are many (`check.py`, `gate.py`): splitting `probe.py` broke
    `call_cost.py`, which only `ci.sh deps --full` told. The selection is
    `tools/ci/unit_tests.py --of`, the Linux lead's.
- [ ] **N131.** `careless.py` says in its last line when it tried nothing, and
  `check.py test` names what a test left in the temporary directory. (Self-review of 12m's
  desktop libraries, 2026-12-26.)
  - [x] `careless.py`: "nothing was tried", and why, in place of "0 bad".
  - [x] check.py test: (done: plan/done/tools.md)
  - [ ] The gate, whose tests of a preset are one run of ctest, and `test --repeat` do not
    look.
- [x] N134. A limit on counted instructions, as frames.json is one on frames: (done: plan/done/tools.md)
  - [ ] Tried with a masked processor only, not on another real one, nor with another
    glibc or patch of Clang 20: a failure there names the compiler it was counted with.
  - [ ] The other components whose README has bench numbers have no limit yet; one is added
    with a few cases when its hot path is next touched.
- [ ] **N130.** `winvm.py run`: `--again PART` also for a part that has no result yet; a line
  with the minutes when each start of the machine ends; `--short`, the 20 minutes that a
  batch needs (installed and removed, the card taken out, one place of the movement). And
  a program in the tree that plays a WAV file through `contour_effect` and prints the
  levels that `installer.py` expects, which a scratch program computed. (Self-review of
  Contour's movement for Windows, 2026-12-26.) That program has its third user now; and
  `winvm.py lend`, with a section in its README for another worker's trial. (Self-review of
  Contour's loud level, 2026-12-26.)
- [ ] **N122.** A gate's recorded times keep the load and the number of jobs beside them, the
  price uses both, and a gate that passes 20 minutes says so while it runs. (Self-review
  of tools batch 16; the open sub-items of N109.)
  - [x] The load and the jobs are kept (`build/gate/beside.json`), and the gate says when it
    has passed 20 minutes, with how many steps are left (`tools/gate_watch.py`).
  - [x] The price uses both (tools batch 18): a first time goes by its jobs, as eight cold
    builds with 1 job took 1.9 to 3 times as long as with 3, and every time by a load over
    the number of processors.
  - [ ] Only 21 times had been kept with their load, in two checkouts, none of them over the
    number of processors and none a first one with other jobs. So how near the new price is
    has not been measured, nor the load's half of it; count again after some twenty gates.
- [x] N129. merge.py tests runs, and the gate names, the tests of a component whose script, page or... (done: plan/done/tools.md)
  - [ ] A name that a script puts together from parts, as `DOCS + 'README.md'`, is not
        found.
- [ ] **N111.** Small ones for pages. (From the self-review of Contour's movement,
  2026-12-26.)
  - [x] The comparison of places is a function, `pushes` in `tools/browser/page.js`: given
    the controls and what each is about, it says what else moved.
  - [ ] `website_contour_looks_test` still has two comparisons of its own, and `pushes` as it
    is would weaken both (tools batch 17 looked, and changed nothing): one goes through 36
    settings at each of ten widths, heights included, without drawing a frame between them,
    where `pushes` draws two frames a press and looks at no height; the other compares all
    widths before and after one press that takes a while, and `pushes` waits for none. It
    needs an `await` of the press and the heights as an option first.
  - [x] `run_page.py` prints the console's errors when a page gives no report.
  - [x] `precheck` names the other components that the branch changed, with the command
    that checks them all.
- [ ] **N110.** `tools/usage/careless.py` misses nothing in silence. (From the self-review
  of careless.py's second part, 2026-12-26.)
  - [x] It runs the tests that a test's fixtures require and builds what is missing (five whole runs did... (done: plan/done/tools.md)
  - [x] `check.py gate` runs it over the changed examples of a library or driver, for 50 s
        a component after they are built (the step `careless`). A new bad line fails the
        gate; a known one does not, and what no time was left for is named.
  - [ ] Not tried by any run, as no command line of theirs succeeds in the cage: 35 of 586
        examples, most of them the network's, which want a peer. A cage with a peer in it
        is a larger work.
  - [x] It prints the seconds of each part when a run is more than 10 s over its limit, and takes... (done: plan/done/tools.md)
  - [ ] Why one run limited to 9 s took 61 s is still not known: the same command took 13
        s in four runs of the old tool, and 13 and 15 s in two of the new one.
- [ ] **N117.** What a removed worktree's gates and mutations took stays known:
  `build/gate/times.json` and mutate's times go with the worktree, so no checkout here has
  a time of a gate of `netstack` or `quic`, the longest ones, and `tools/gate_price.py`
  prices them from other components. (Tools batch 16, 2026-12-26.)
- [ ] **N119.** `ci.sh deps` took 2 min 35 s of the 3 min 28 s of a warm gate of `arena`,
  and 3 min 40 s of a cold one, since `tools/` had changed: the stages that a change of a
  tool needs run side by side, or fewer. (`tools/ci/`; tools batch 16, 2026-12-26.)
- [x] N109. check.py gate says its price first and, over 20 minutes, runs nothing without --yes; it... (done: plan/done/tools.md)
  - [ ] A cold gate that is priced under 20 minutes can take longer and is not stopped, as
        that of `fat`: one other checkout had timed its steps (linux-asan 230 s, here 600
        s). The price goes by the load and the jobs since N122, but does not know what
        ccache holds.
  - [ ] The build of `--dependents` is priced as if ccache held nothing: 4 minutes for
        `fat`'s users, which took 22 s with their tests.
- [x] N107. mutate.py --touched [REV] names the entries that a branch's change left without their... (done: plan/done/tools.md)
  - [ ] A header of the lowest libraries is behind thousands (`lease.hpp`: 6,390, of which
        251 were reached): it says so and exits 3; `--yes` takes them all, in hours.
  - [ ] A header that no unit of the entry's preset has been built with here is
        `not known`: the include graph could name a unit that includes it.
- [x] N104. Runs an example carelessly, tools/usage/careless.py NAME: (done: plan/done/tools.md)
  - [ ] Not repaired, as others work there: `tls_first` (`tls-stream`) ends with an
        uncaught exception for a directory; `uring_disk` returns 0 after
        `failed: I/O failure`; `http_fetch`, `quic_hq` and `whos_there`, and of the
        drives' `fat_card` and `partition_file`, return 0 when their output cannot be
        written; `fat_first` and `exfat_first` return 0 on a full disk; `grid_first`
        (`text-grid`) leaves half a picture there and does not say so. `contour_listen`
        (`contour`) takes `4,5` and `4x` for 4, writes over a song that is called
        `contour.wav.part`, and fails without a word when the band's file cannot be
        written.
  - [ ] Not tried: a path inside a word (`--in=FILE`), a directory as an input, files that
        an example finds below its directory, and two runs at once.
- [ ] **N98.** `ci/cost.py estimate` refuses a name that is no preset (it said 0 s for six
  component names). (From the self-review of the everyday libraries, 2026-12-26; its other
  half, `check.py test --changed`, landed with tools batch 15.)
- [ ] **N97.** (`commit_checks.py` compiles the mutants of new and changed entries, or
  names them, since tools batch 15: two that did not build had been committed.)
  `no_shell_edits.py` refuses inline Python that writes outside a checkout, or under
  `build/`, although its message says that it does not. (From the self-reviews of
  Contour's page and library, 2026-12-26.)
- [ ] **N96.** `usage.py setup` counts the lines of each example before its first useful one,
  `usage.py openings` prints each guide's first paragraphs with its grade, and `decisions.py
  items NNNN ITEM` prints an item's whole text. (From the self-review of decision 0261,
  2026-12-26.)
- [ ] **N94.** `hello_qemu_test.py`, when a line is missing on the console, prints the nearest
  lines and every "dropped N records"; and `screenshots.py` prints the room left under the
  recording's size limit, with a warning under 10 %. (From the self-review of the
  recording, 2026-12-26.)
- [ ] **N140.** `tools/browser/look.py`: `type=` also sends `change`, as a hand that lets
  go does (its pictures of the studio show Undo disabled after a change, which a reader
  took for a fault); a `click=` whose selector finds nothing fails; and a tall page is cut
  into columns that fit one picture. (From the site on a telephone, 2026-12-27.)
- [ ] **N92.** `ci.sh outer` ends at `linux-gcc-dependents` with "the changed components' own
  tests have not all passed at this tree" for a test that no stage of the run selects:
  `linux-gcc-changed` starts from a newer commit than the dependents do, so a component
  changed between the two is not tested again when its record is stale. The changed stage
  should take those tests in. The tier run in another checkout gets past it. (The PC's
  lead, a round that failed twice with no failing test, 2026-12-25.)
- [ ] **N186.** A second `check.py done` on one commit repeats passed tests: 12 of the 16
  that the first had passed, before the 3 mutation entries that were left. Cause unknown.
  (The benchmark suite, 9ee67e13d, 2026-12-29.)
- [ ] **N185.** `check.py done`, from the self-review of `web::serve` on every core
  (2026-12-29):
  - [ ] It keeps the steps of precheck that finished, as it keeps passed tests, so that a
    second run goes on where the first was stopped; and it says before it starts when the
    changed components are too many for precheck to fit, with the command that runs it
    alone (eight components: 3 min 44 s, "NOT FINISHED" twice).
  - [ ] "Failed the last time" names the worktree and commit of the failure when they are
    not this tree's.
- [ ] **N184.** `tools/merge_notes.py [REPORTED_COMMIT]`: for a worker's self-review, the
  commits on `origin/main` after its reported head (or after the merge commit), each
  with id, subject and changed paths, instead of a 500-line `git show` read by hand.
  (From the 12i batch 1 self-review, 2026-12-28.)
- [ ] **N90.** A script that compares themes at a revision with the tree's, for N brands
  in both modes: how many changed, in which roles and by how much, and any new finding of
  `check`. (From the self-review of the blue gap, 2026-12-25; its second request, a probe
  against the headers of a revision, is `tools/probe.py --at REV` and `--against REV`.)
- [ ] **N89.** Three from the self-review of the website's routes. (2026-12-25.)
  - [x] `tools/browser/look.py` types text into a field: `type=SELECTOR=TEXT`.
  - [x] The page tests' runner shows what differs from an expected text, and writes the
    new one when asked: `run_page.py --write-expected`, for a test
    `VTR_PAGE_WRITE=1 tools/check.py test NAME -p wasm`.
  - [ ] The hook on shell edits lets a relative path under a checkout's build folder
    through, as its message says.
- [ ] **N88.** `tools/netns/example_net.py` types an example's session, the commands of its
  `.out` file, into a shell on a pseudo-terminal and compares: `nc -ul ... &` passed in the
  driver and stops for a person. And `commit_checks.py` asks about tracked files that a
  script changed, which the hook on shell edits does not see, if it can tell. (From the
  self-review of the first programs that meet something real, 2026-12-25.)
- [ ] **N87.** A script beside `tools/perf/insn.py`: one function in several versions over tables of
  inputs, both compilers and "as in an image", instructions and times in one table; and
  `mutate.py --seeds N` for a test built from a generator: in how many seeds the mutant
  dies. (From the self-review of the router's matcher, 2026-12-25.)
- [ ] **N85.** `winvm.py run` says its parts with their minutes before it begins and does
  the doubtful ones first; `vtr_example` can say that an example is only compiled, and why.
  (From the self-review of Contour's installer, 2026-12-25.)
- [ ] **N84.** `trace_names.py --dump IMAGE` prints the line table (function, file, line,
  source, level). (From the self-review of the error page,
  2026-12-25.)
- [ ] **N83.** Three small ones from the self-review of 12m's failure reports (2026-12-25):
  `footprint.py diff` says when the target links none of the changed files; `insn.py
  --by-function` with a base prints both sides; `check.py build --at` accepts a directory
  under `build/scratch/`.
- [ ] **N82.** `check.py test NAME --write-expected` for page tests, which lists the new
  lines that hold "false" and asks to read them: the runner's own switch wrote a real
  fault down as the expected text. (That a gate runs the site's script tests is C72,
  done.) (From the self-review of the website's part 2, 2026-12-25.)
- [ ] **N80.** `tools/known_skips.json` has a group for skips that a preset's emulator
  causes on any machine (qemu's user mode: three entries stand under this PC's name).
  (From the self-review of tools batch 14, 2026-12-25.)

Done:
