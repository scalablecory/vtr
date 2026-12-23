# Tools

Tool requests: what the self-reviews and reviews found missing or misleading in
`tools/`, one item per request with the session that filed it. Like
[upkeep.md](upkeep.md), this file belongs to no phase and gates no milestone; an item
is done in a commit of its own when a light slot is idle. The items moved here from
phase 13h on 2026-12-14 with the owner's approval
([the reorganization](reviews/2026-12-14-plan-reorganization.md), change 2), word
for word; the ones nested under Q1 there are top level here (shifted left by two
spaces). Ticked items stay as the record.

## Tools

- [ ] From the Windows PC's 13g and 13i self-reviews (2026-12-22):
  - [x] `check.py gate NAME[,NAME..]` runs lint and `ci.sh deps` once for all the names
    (`GateSeveral` in `tools/tests/test_check_targets.py`).
  - [ ] `ci.sh deps` names the failed unit tests in its summary, and a failed log
    survives the next run (a concurrent run overwrote the only record of one failure).
  - [ ] `check.py test --repeat N` for QEMU tests.
  - [ ] `decisions.py governs --write NNNN`, one record at a time.
  - [ ] `footprint.py` counts RISC-V's `amo*`, `lr` and `sc`; then
    `gheap_page_footprint` is registered on qemu-riscv32.
  - [ ] A short listing of a benchmark's measured loops.
  - [x] `gate_binary` excludes `.dtb` files, with a case in
    `tools/tests/test_check_targets.py`.
  - [x] `symbolize.py` and `trace_names.py` start `llvm-symbolizer` without
    `DEBUGINFOD_URLS` (it sent build ids to debuginfod.ubuntu.com and waited, 842 s
    deps runs), with a test each.

- [ ] From the QUIC/HTTP/3 suites self-review (2026-12-23):
  - [ ] `interop_runner.py --sweep`: every case's seconds and the total, refusing to
    start while old runner containers or networks exist.
  - [ ] `check.py labels LABEL`: every place under `tools/` that selects or excludes a
    ctest label.
  - [ ] One runner case list, read by CMake, `interop_runner.py` and the image's
    `run_endpoint.sh` (today three copies kept in step by hand).

- [ ] From the mDNS and IPv6 self-review (2026-12-23):
  - [ ] `check.py hosts TARGET [--build]`: list and build every host a target is defined
    for (a missing Linux alias failed the gate after the edited hosts passed).
  - [ ] `mutate.py --since main --by-line`: new entries plus those whose quoted line or
    enclosing function changed, not those whose shared test file only gained cases (85 of
    90 log entries, 77 min, against 14 entries, 48 s).
  - [ ] `mutate.py` compiles new entries before any baseline and stops on an invalid one.
  - [ ] hello-web's QEMU script: one `--rtc` option in place of `--no-rtc` and
    `--now-before-lease`.

- [ ] From the one-tls-server self-review (2026-12-22):
  - [ ] `decisions.py renumber OLD NEW`: the record, its citations and the index (by hand,
    about 15 edits over 20 files).
  - [ ] `mutate.py --skip-proven`: skip entries killed at the same code (10 of a closing
    run's 11.7 minutes re-proved such entries).
  - [ ] A probe-coverage listing: which libraries `tests/freestanding/` instantiates.
  - [ ] `footprint.py diff` over several witnesses with the base built once (six serial
    diffs, about 4 minutes each).

- [ ] Two `ci.sh deps` tool tests fail under load (load 7.5, a 338 s deps run,
  2026-12-22) and pass alone: test_screenshots_dashboard's "a log stream that ends is
  stale whatever it showed" (its 2 s fill wait) and test_tcp_control's "successful
  collector reaps and reports packet cap and kernel drops" (1 != 0). Neither may depend on
  wall-clock time.

- [ ] From the test-suites research self-review (2026-12-22):
  - [ ] A new script, tools/research/repo_facts.py: one line per repository (canonical
    name, licence with the LICENSE file as fallback, last release, last commit) on
    GitHub, GitLab and Codeberg.
  - [ ] Backticked ctest names in `research/` checked to exist (`docs_check.py` or
    `compliance.py cases`); four were wrong from memory.
  - [ ] An inventory of the tests that run an external suite or peer.

- [ ] From the HTTP/3 follow-ups self-review (2026-12-22):
  - [ ] `mutate.py` takes several specs in one run, and `--only rewritten` selects older
    entries whose `from` lines the branch rewrote (`--only branch` missed five).
  - [ ] `footprint.py` reports unsized .rodata contributions per input section (4.6 KB of
    hello_web's growth had no symbol).
  - [ ] `compliance.py` says when a cited test file is not yet tracked by git.

- [ ] From the accept-loop batch self-review (2026-12-22):
  - [ ] `check.py gate` rebuilds a component's standalone tree only when its own or a
    dependency's CMake files changed (http and http2 rebuilt standalone, 327 s, when only
    netstack's and uring's changed), reuses a `ci.sh deps` result for the same HEAD, and
    prints its five slowest steps.
  - [ ] `footprint.py diff --witnesses FILE` (one sections line per witness) and `--grep
    REGEX` over saved binaries (`--top N` hid the multishot symbols).

- [ ] From the Windows PC's StorVSC, heap round 2 and over-aligned frames notes
  (2026-12-22):
  - [ ] A lint: an `alignas` above 64, or a type that has one, as a coroutine's local or
    by-value parameter is refused (`.claude/rules/drivers.md`, "Over-aligned objects").
  - [ ] The over-aligned locals scan (each Clang unit to IR before optimization, locals
    aligned above 64 listed) as a tool, run by hand before a milestone; the request is
    `plan/adhoc/overaligned-frames.md`.
  - [ ] `cmake/vtr.cmake`'s functions refuse arguments they cannot place, and a target
    without `SOURCES`.
  - [ ] `gheap_compare` takes `--builds A,B,C --rounds N` (rotated order, medians and
    spread, raw lines kept, exit 1 when a side or round is missing).
  - [ ] `tools/mutate/estimate.py` takes build time from the spec's last run, does not
    count baseline builds twice, and prints a range.
  - [ ] `footprint.py`: where several symbols share an address, a regex matches against all
    of them (a hole in `--atomics-only-in` gates).

- [ ] From the web::h3 batch self-review (2026-12-22):
  - [ ] `footprint.py diff --by-template`: groups a diff's symbols by template, so a
    doubled instance (QUIC's second `tls::server`) shows as one line; `footprint.py
    witnesses OPTION` names programs with and without an option.
  - [ ] `mutate.py --check-spec` warns about an entry whose reason names a sanitizer but
    pins no preset (an ASan-only kill ran on linux-gcc and survived).
  - [ ] `readme_image.py measure` warns when the "other" row grows.
  - [ ] `hello_linux_test.py --keep`, to rerun one fetch against a running host.

- [ ] From the Windows PC's NetVSC, VMBus, heap and shim self-reviews (2026-12-22):
  - [ ] `check.py test` takes several presets, and names the signal that killed a test
    binary.
  - [ ] `mutate.py --repeat N` for entries whose oracle boots an image or depends on time;
    `mutate.py --tally`; an oracle ended by SIGTERM or SIGKILL is `[INVALID]`, not a kill.
  - [ ] `ci.sh fuzz NAME SECONDS` (or `campaign.py`) loads the seeds and prints the run
    in one line.
  - [ ] `rewrap.py` keeps the one-line fields `check_release.py` reads (`Untrusted
    input:`, `Footprint gate:`) on their own lines.

- [ ] From the HTTP/3 batch self-review (2026-12-22):
  - [ ] `tools/fuzz/campaign.py TARGET` builds only the named targets (a 120 s campaign
    took 28 minutes, nearly all a full linux-fuzz build), and its merge keeps
    hand-written seeds.
  - [ ] A quick pre-gate check: release, lint and the 32-bit link probe, in a minute
    (three gates of the batch failed only at release).
  - [ ] `footprint.py diff --base` warns when the base is not the merge base.

- [ ] From the QPACK batch (2026-12-22): `lock.py run -- tools/bench/collect.py` waits on
  itself (collect.py takes the lock its parent holds) until the wait runs out. A tool
  that takes the lock inside `lock.py run` is told so at once, or is admitted as its
  holder's child.

- [ ] `tools/tests/test_tcp_control.py`'s "successful collector reaps and reports packet
  cap and kernel drops" failed once in `ci.sh deps` under a worker's build load
  (2026-12-22, returncode 1 != 0) and passed five reruns alone: find its timing
  dependence.

- [ ] From the kernel_vm.py self-review (2026-12-22): `check.py lint` on a `.c` file
  under `tools/` prints "no changed C++ sources" and passes; it formats such a file or
  says it skipped it.

- [ ] From the L1/L3 batch self-review (2026-12-22): `check.py gate` runs lint first and
  stops on its failure (a lint-only failure came after 34 minutes of tests);
  `mutate.py` compile-checks every selected spec's mutants before any oracle runs (an
  INVALID entry surfaced only at its spec's turn); a `tools/removed_names.py NAME...`
  listing each remaining reference to removed names, one line each, grouped by kind
  (code, CMake, docs, plan).

- [ ] From the selected exchange-source self-review (2026-12-21): diagnose detected
  but unclassified coroutine DWARF names in `frames.py list`. GCC selected simulated
  observer frames were omitted by name handling; raw DWARF retained four exact
  names/offsets with byte size 0xa8. An empty filtered result must distinguish no
  matching frames from unclassified names, retaining the raw evidence for inspection.

- [ ] From the upkeep after TAP audit (2026-12-21): correct `adhoc.py list`'s
  worktree field against Git's worktree registry. At main3040b62d it reported no
  worktree for active `vtune-profile`, while `git worktree list --porcelain` showed
  branch refs/heads/vtune-profile at /tmp/vtr-vtune-profile. Retain a fixture with
  a worktree whose directory differs from the branch name; inventory output must
  distinguish absence from an unsupported lookup. Evidence:
  /tmp/vtr-m5-upkeep-after-tap-adhoc.log and its worktrees.log counterpart.

- [ ] From the M5 TAP/holes self-review (2026-12-20): make `cmake_tests` support
  loop control or reject unsupported semantic commands explicitly. Its silent
  `continue()` omission added 28 nonexistent hosted checks on each freestanding
  profile. Compare discovered registration against configured hosted and
  freestanding profiles without suppressing valid tests.

- [ ] From the tidy target self-review (2026-12-19), repeated by the M5 TAP/holes
  self-review (2026-12-20), moved up: a compact Tidy ownership explanation using
  existing compile, Ninja and CTest metadata. Summarize profiles, command variants,
  missing header graphs, contract owners and current passed coverage, with
  exceptional sources listed. Include selected-TU counts and actual lint-cache
  reuse reasons. A compiler-cache hit is not a Tidy-cache hit; HTTP's 189 TUs took
  238.0 s, and a repeated 32-TU gate took 85.8 s despite an unchanged-source cache
  assumption. Reuse existing helpers instead of ad-hoc inventories or a larger runner.

- [ ] From the counted-parts self-review (2026-12-20), repeated by the adjacent
  receive and native TCP close reviews and moved up: extend existing `footprint.py diff`
  with optional retained inputs, hashes, compile provenance and every physical section before
  temporary cleanup. Keep concise grouped sections and folded symbols; avoid another
  command. `--workdir` currently names a temporary directory removed afterward.
  Adjacent retained 17 ELFs/six manifests manually; root-normalized commands and raw
  sections distinguished debug paths, build IDs and assertion-line metadata from
  code growth. All allocated section sizes matched across five unselected pairs.
  Parser experiments repeat the request: retain padding and unwind separately;
  selected split code grew 112 text/16 unwind bytes while padding shrank 128 bytes.
  Native TCP close repeats and extends it: retain revision plus any dirty patch/hash,
  compiler/configuration and actual dependency inputs, with immutable capture outputs.
  The selected source-wait review (2026-12-21) repeats this request: temporary raw
  baselines were deleted despite `--workdir`, requiring a separate assigned capture
  tree for both plain fixed and plain paged consumers on GCC and Clang.
  The selected exchange-source review (2026-12-21) extends this request: an optional
  complete allocated-section size-map comparison and raw defined-symbol equality
  summary for the same BASE/CURRENT ELF pair. All four default pairs matched
  (32 GCC sections, 29 Clang); retain exact base/target/preset/selected policy inputs.
  The native-capacity review (2026-12-21) repeats it: Clang HTTP headline sections
  and symbol bytes matched while .eh_frame shrank four bytes and two zero-sized
  local labels were renamed. Report all signed allocated-section deltas, separate
  zero-sized labels, and distinguish literal equality from no positive allocated
  cost while retaining raw mismatches and tool exits.
  The HTTP source-bindings review (2026-12-21) repeats it: add each program's
  `frames.py diff` line, treat GCC's numbered local constants (`C.2507.0`) as equal, and
  refuse a binary older than its sources (a refused build left a stale one measured).
  Extend this command rather than introducing a separate capture.py command.
- [ ] From the M5 trace-lifetime self-review (2026-12-19), repeated by TCP metadata,
  native HTTP continuation, counted-parts, adjacent receive and native TCP close
  reviews, moved up:
  compare required per-spec mutation selections with retained entry results and
  report missing coverage before closeout. Record selection/composition scope,
  expected survivors, compile-pass, compile-unchecked and invalid inputs separately
  from oracle verdicts. Label historical/superseded evidence; branch-only development
  results must not masquerade as the full affected selection. Extend retained results
  with source/replacement hashes, effective preset/oracle, compile status/reason,
  baseline, verdict, elapsed and aggregate exit, including absent compile databases
  as a reason. Invalid compiles are not kills, and an unchecked prepass is not C++
  compile proof. Preserve actual command-oracle baselines and verdicts separately.
  Include repository-relative spec
  paths and distinguish unique entries, repeated proofs and retained results.
  Counted-parts joined current 72 and retained 97 into unique 169; adjacent joined
  ownership 14 retained plus two reproofs into 16, integration 15 retained plus six
  current proofs into 21, with 18 unchanged reader proofs explicitly bounded.
  Basenames alone previously confused web 272–273 with netstack entries.
  Parser experiments repeat this request: 25 final entries plus two label entries
  include reproofs, not 27 new faults; total mutation elapsed was not emitted.
  Native TCP close joined 189 final-source entries and three retained proofs into
  192 dispositions across 33 logs. Include every member of a combined oracle,
  restoration evidence and retained-proof origin; produce the ledger during the run.
  TAP/holes repeats this request: its 337 dispositions join 263 retained proofs,
  five already-current proofs, 68 affected reproofs and one held task. Preserve
  complete linked-object/header/script closures and command identity for reuse;
  distinguish 65 compiled mutants from three unchecked CMake-command prepasses.
  Adapter lifecycle review repeats this request: record historical proof revision
  and missing execution metadata separately from source equality. Its 29 current
  entries joined 74 historical entries with unknown historical effective preset;
  repeated execution counts must remain separate from unique covered entries.
  The selected source-wait review (2026-12-21) repeats it: distinguish unchanged
  filtered assertion bodies from a changed shared test binary without treating them
  as equal consumed closures. Its 107 retained proofs remain historical beside
  19 current proofs (18 GCC, one ASan). Preserve an explicit nondefault preset when
  appending a killed entry and show effective per-entry presets before closing runs;
  supporting per-entry overrides already exists, but a one-off override is not a record.
- [ ] From the 12g (e) IPv6/mDNS self-review (2026-12-15), repeated by the M5
  trace-lifetime review (2026-12-19), counted-parts and ordinary SEND/adapter reviews
  (2026-12-20), moved up: replace mutation estimate build/boot
  constants (30 s host, 120 s image) with measured per-preset baseline/build/mutant
  costs, distinguishing cached and cold runs. T2's Linux/cxxabi/trace estimates
  were 16/32/66 minutes; actual affected scopes took 35.46/119.89/115.33 seconds.
  Counted-parts uring/arena/pools estimates were 36/54/32 minutes versus actual
  112.795/195.695/222.906 seconds; its corrected core 72 took 398.837 seconds against
  58 minutes. Retain actual rebuilt targets and distinguish TAP command oracles from
  QEMU boots rather than inferring execution from an "image" cost label.
  The SEND repair's six "image" entries were named `uring_tap_netns` wrappers;
  their 32-entry group took 253.33s. Resolve a registered wrapper's actual command
  before classifying its execution. Extend existing `--estimate`; do not add another
  estimate command.
- [ ] From the 13j E1 self-review (2026-12-13), repeated by the M5 contract verdict
  review (2026-12-20), moved up: a `decisions.py governs --diff` mode,
  so a rewrap is told apart from a real change; the merge-worker skill's brief
  asks for existing paths only in a Governs line, with planned ones in the text.
  Add record-number selection for normalization/write and check/diff output. Adding
  0119 normalized 23 records, requiring unrelated sorting to be reverted. Keep the
  existing `decisions.py check` as the coverage check; no separate command is needed.
- [ ] From the adapter lifecycle self-review (2026-12-20): extend `check.py build`
  with explicit-target planning using the existing `test --plan` step machinery.
  Build-only consumers and link probes should report their named scope without
  borrowing a CTest registration or falling back to a whole-tree target.
  The selected source-wait review (2026-12-21) repeats this for gate planning: expose
  component-all and standalone dependency consumers before execution, using the
  existing target graph rather than another runner.
- [ ] `footprint.py diff --symbols --disasm NAME`: a grown function's disassembly
  before and after (the ready line's +114 bytes were read by hand).
  Repeated by the native TCP close self-review (2026-12-20), moved up: support explicit
  unaffected consumers too, retaining raw instructions and comparing opcodes,
  operands and target symbols after normalizing only address relocations.
  Unchanged sizeof hid a two-byte UDP initializer change; static equality is
  not a runtime speed claim. Reuse the retained-input capture request above.
- [ ] From the 13j tls_stream self-review (2026-12-14), repeated by the M5 native TLS
  record-adapter review (2026-12-19) and adjacent receive review (2026-12-20), moved up:
  shorten a header-only library's standalone gate while preserving packaging and
  component-consumer checks. The earlier tls-stream build took 207 s; the record
  adapter cold build selected 599 targets, taking 302.3 s plus 37.4 s of tests while
  component consumers compiled at steps 1-5; its warm build/tests took 2.1/34.9 s.
  Adjacent HTTP selected 520 cold steps
  (360 CXX compiles, 160 links), taking 280.6 s plus 31.7 s of tests; warm build/test
  took 0.1/19.9 s. Report component/dependency targets and avoid unrelated dependency
  consumers. Cache warmth does not repair oversized cold selection.
  Parser experiments (2026-12-20) repeat this request: HTTP2/QUIC cold standalone
  builds took 320.6/335.5 s plus 33.8/55.1 s tests, including dependency test targets.
  Selected source waits (2026-12-21) repeat it: async component-all selected
  275/277/275 steps on GCC/Clang/ASan (49.7/85.4/119.3 s); standalone build/tests
  took 119.3/10.0 s. These are observed steps and stage times, not cache-hit counts
  or a claim that every step compiled cold. Preview test-dependency expansion too.
  Selected exchange sources (2026-12-21) repeat it: ASan async component-all selected
  285 steps/105.0s; forced standalone builds for async/uring/simulation took
  118.6/124.9/119.7s, plus 10.1/14.7/10.3s tests. These are observed build steps,
  not cold compile counts; the combined gate took 737.79s.
- [ ] From the native TCP close self-review (2026-12-20): extend check.py's existing
  keep_failed retention to failed configure/build logs. Keep timestamped copies with
  preset/target identity before a later build overwrites the standard log, and link
  bounded compiler-error excerpts to the complete retained diagnostics. Test failures
  already have retention; build() still reports the replaceable preset-build.log.
- [ ] From the M5 native HTTP continuation self-review (2026-12-19), repeated by
  counted-parts and adjacent receive reviews (2026-12-20), moved up: persist gate
  stage/aggregate results independently of the owning session, with agent, handle,
  PID, revision/input identity, completed stages, start/end, actual elapsed and exit.
  Distinguish log-write intervals from elapsed time. Adjacent's first log interval
  was 970 s; the corrected full gate's direct stopwatch was 288.86 s. Per-stage
  passes must not become an overall pass, and a live job must not be restarted to
  recover output. The warm rerun used `/usr/bin/time` to retain its aggregate result.
  Parser experiments repeat the request: preserve completed stage and actual owner
  exits independently; file-write intervals do not establish total batch elapsed.
  Selected source waits (2026-12-21) repeat it: the complete gate's log-write interval
  was 590.15 s, with owning exit zero; no independent stopwatch was captured.
  Launch captured Python progress unbuffered and persist monotonic aggregate timing.
  Selected exchange sources (2026-12-21) retained direct stopwatch 737.79s and actual
  owning exit zero for the combined three-component gate. Preserve this aggregate
  separately from per-stage passes and the under-five-minute inner-tier objective.
  Native capacity (2026-12-21) records actual183.25s, including deps108.2s and
  tidy17 translation units9.2s. One complete gate supplied deps/release without an
  identical preliminary run; unchanged packaging correctly skipped standalone.
- [ ] From the counted-parts self-review (2026-12-20), repeated by adjacent receive
  and moved up: label lock/collect limits as maximum admission load; distinguish
  admission, sampled range and release load. Counted-parts admitted below 1.0 then
  sampled 1.18; admission does not establish a continuous bound or speed claim.
  Adjacent retained raw zero/N function profiles, six wall logs, two separate idle
  logs and sampled loads in a scratch script (admission0.30/range0.295–0.713/end0.737,
  actual44.935s). Extend existing output/retention; label median-of-process-medians
  separately from collect's fastest median and keep idle exit work out of counters.
  Parser experiments repeat and extend this request: support bounded parameter
  selections and expected compiled fixture/comparator/count metadata in existing
  insn/collect retention. Their 459-cut batch retained 1850 rows/9258 terminal
  processes and source/module hashes; summaries need pointwise deltas as well as
  means, independent maxima and ties. Admission 0.83, samples 0.827–1.783 and release
  1.135 did not establish continuous quiet or a confident wall-speed claim.
  TAP/holes repeats it: retain interleaved/reversed bounded wall sweeps and
  failure/finally records alongside exact-count instruction/syscall and separate
  idle phases. Its HTTP admission 0.94 later sampled 1.93457; wall observations
  still do not establish a quiet speed claim.
- [ ] From the M5 CI scope self-review (2026-12-20): add a read-only scoped
  listing mode to the existing CI runner. Reuse preset selection and report actual
  generated test names, commands, required properties and scope identity without
  running tests or recording ledger outcomes. Status reports pending work and the
  retained selection manifest reports names; neither replaces the command/property
  inventory used to verify nine registrations and five selected tests per scope.
- [ ] From the RP1 GPIO self-review (2026-12-13), repeated by the M5 CI scope
  self-review (2026-12-20), moved up: `check_release.py` gains a names-only mode
  that needs no build. Report selected component counts and reject unmatched
  `--only` component names: `--only https` exited successfully while selecting no
  manifest component because HTTPS is an example. A complete scan supplied the
  actual release evidence; a zero-selection result must not claim that coverage.
- [ ] From the 12d HTTPS-on-host self-review (2026-12-14), repeated after the
  cold-prerequisite, M5 trace-lifetime and no-GC probe reviews (2026-12-19), moved
  up: `check.py test` identifies unlabelled script tests and their whole-tree
  fallback before compiling, requiring explicit opt-in for that fallback or a
  named-only mode. The existing `--plan` exposes it; the no-GC task interrupted
  one accidental broad attempt despite that warning.
- [ ] From the M5 trace-lifetime self-review (2026-12-19), repeated by the no-GC
  probe review and moved up: a runtime/link-selection report taking preset,
  target/binary/map paths and expected capacity, showing actual generated option
  order and final GC selection, whole-archive ranges, wrap providers, archives,
  retained members, capacity symbols and sections. Extend this report rather than
  add a separate link-policy command. Symbol presence alone does not prove coverage.
- [ ] From the upkeep-after-cache self-review (2026-12-19), repeated after the
  validation-batch, upkeep-after-diagnostics and upkeep-after-reasons audits and moved
  up: a read-only upkeep count report by revision, with explicit units for ratcheted
  files, individual findings, held components and proposed numbered decisions
  (excluding the template). Accept ratchet paths and scan logs, preserve provenance,
  and reject unfamiliar field shapes. Reuse existing ratchet reporting where suitable;
  report data without modifying ratchets or accepting decisions.
  The upkeep after TAP self-review repeats this request: bounded shape/count queries
  should replace complete raw ratchet output while preserving typed units and provenance.
- [ ] From the ordinary interoperability peers self-review (2026-12-19), repeated
  by the host HTTPS diagnostics, reason and native TLS record-adapter reviews and
  moved up: a retained test-log
  summary taking preset/test names or an artifact ZIP and testcase, reporting provenance
  (explicit run and revision), assertion totals, skips, batch counts/time, largest
  individual case, named-case status/time, bounded failure output and selected counters
  from complete logs without rerunning tests. Keep batch and individual timings distinct.
  Include mutation batches using the per-entry provenance requested above: source
  hashes, effective policy, clean baseline and compile/invalid/verdict counts, live
  handle or terminal exit, and surviving artifact paths. Capture summary/causal
  artifacts before log rotation; never infer batch totals from the number of
  remaining failure files.
- [ ] From the capacity-contract owner self-review (2026-12-19): make
  `check.py test --plan` establish CTest metadata freshness or explicitly report
  stale registration before listing prerequisites. After the registration moved,
  an old image label remained until a named build.ninja refresh; the subsequent
  plan correctly selected only the stress archive. Preserve the mode's promise
  to build and run no test targets.
- [ ] From the ordinary interoperability peers self-review (2026-12-19): a bounded
  prerequisite report taking a declared interpreter and peer list, printing the
  selected executable paths, versions, import origins and required capabilities.
  Reuse the existing explicit-executable probe request where appropriate; add this
  when another provisioning task repeats the inspection.
- [ ] From the ordinary interoperability peers self-review (2026-12-19): when
  extending the hashed-wheel installer, add a tiny offline wheel fixture proving
  artifact rejection independently of host packages and network access.

- [ ] From the cold-prerequisite self-review (2026-12-19), repeated by the nginx
  startup review: a bounded package
  extraction evidence helper taking an image digest, package names and output
  directory, recording package versions, extraction paths and loader dependencies
  under the caller's UID. Preserve ownership and distinguish container evidence
  from the development host's installed packages. A peer-startup mode takes the
  effective UID and executable/script, recording exit status and complete bounded
  logs without installing host services.

- [ ] From the validation-batch upkeep self-review (2026-12-19): include the full
  stage-log path in successful compact CI summaries, so collecting counts and
  warnings does not require guessing the stage's log location. Keep output short.

- [ ] From the cold build-check self-review (2026-12-19): an explicit-executable
  Ninja build-check probe, taking an already installed executable and reporting
  its resolved path/full version, the existing owned fixture's relevant dry-run
  explanation and build-check verdict. Do not install or silently choose a tool.
  Reuse the fixture rather than repeating ad-hoc setup/build/teardown commands
  when another version investigation is needed.

- [ ] From the error-page keepalive self-review (2026-12-19): a read-only
  `readme_image.py embedded-file` comparison, taking an EFI path, expected source
  file and optional payload delimiters. Report source bytes/digest, exact embedded
  match, and an identified older payload's bytes/first difference. Fail absent
  exact matches; matching one payload does not establish whole-image currentness.
  Prefer a named build in an owned tree. This would have detected the stale ARM
  dashboard before its failed boot.

- [ ] From the upkeep-after-cache self-review: an explicit aggregate-only API-comment coverage
  report. `source_lint.py` already has a component substring filter and always
  prints the all row; reuse that reporting path without printing every component
  or relying on a magic nonmatching filter.

- [ ] From the KVM DNS limits self-review (2026-12-19): a concise named-test result
  query in `check.py`, showing the preset's registered command, build target, recorded
  status and exact elapsed time. Reuse existing metadata and test logs to replace
  repeated manual path and timing lookups; distinguish a recorded result from a
  current result at this tree.

- [ ] From the Tidy reporting self-review (2026-12-19), repeated after upkeep's
  unsupported help probes: make `tools/ci/run.py --help` print usage without starting
  stages, and reject unsupported options before choosing a default tier. Prove both
  with fixtures that detect stage execution. Seen again (2026-12-21): `--help` ran the
  full outer tier for 1201 s, because `main` reads a first argument that starts with `-`
  as `outer`; an option after a tier (`tools/ci.sh outer --help`) is ignored the same
  way. `tools/ci.sh --help` alone prints usage; the tiers and `status` it passes to
  `run.py` need the same refusal. Review the filename-oriented
  `source_lint.py` and `size_check.py` help behavior too; today an unsupported help
  flag is counted as a filename rather than explaining usage.

- [ ] From the minimal no-fetch self-review (2026-12-19): clarify alias accounting
  in `footprint.py diff --symbols`. Label totals as name-summed and distinguish
  them from section sizes or distinct-address code bytes: GCC's two constructor
  aliases can name the same 99-byte implementation. The existing `check --alias`
  validates shared addresses but does not clarify the diff's totals.

- [ ] From the workers' self-reviews (2026-12-13), the tool gaps that this phase's own
      Python checks hit first:
      - [x] `tools/mutate.py --cmd CMD` (and a `"cmd"` field in `--spec` files), so a
            Python tool's unit tests can be the oracle. Each tool's mutations go in a
            spec beside its tests. A `.py` mutant that does not compile, a run of no
            test, an all-skipped run and a timeout are `[INVALID]` (`--self-test`).
      - [x] `check_release.py` reads every preset's test names from its CMake files
            (`tools/cmake_tests.py`), falls back to ctest where a tree is configured, and
            reports a preset it can read neither way as unchecked, not as failures;
            `ci.sh release` configures only linux-gcc (the manifest).
      - [ ] `compliance.py check` does the same for names it cannot look up in an
            unconfigured build tree.
      - [x] `ci.sh deps` notices a linux-gcc manifest older than the CMake files or
            `cmake/registry.json`, and reconfigures or says so: it names the newer file
            and configures again (80 s once, then 8 s).
      - [ ] `tools/probe.py --headers H...` compiles each header alone, and `--like
            TARGET` takes a test target's include paths (A2 workers wrote loops; a twin
            header could not be compiled alone). Also `--include DIR`, for a header no
            configured component owns yet (the 12g font header was compiled by hand
            with g++-14 and clang++-20).
      - [ ] `tools/review_rows.py REPORT`: each row of a review table with the current
            text at its cited lines, so rows a later merge fixed show at once (A2 areas
            05 and 07: 8 of 18 rows were already fixed, found one at a time).
      - [ ] `ci.sh compliance` skips itself when no matrix and no cited file changed
            since its last pass.
      - [ ] `tools/release/bump.py` fails on an `## Unreleased (...)` heading instead of
            skipping it (four CHANGELOGs had one; made bare 2026-12-13).
      - [ ] Fan-out prompts give each parallel worker its own anchor line in a shared plan
            file (four A2 merges conflicted at one line).
      - [ ] After C3 to C15: each rule's state (enforced, ratcheted, advice) is a tag on
            its line in its home file, and `.claude/README.md`'s inventory is generated
            from the tags (the C1/C2 self-review: the state is kept twice and will
            drift); then CLAUDE.md drops its "Checked:" notes, toward ~120 lines.
      - [ ] The release ratchet (521 held, 2026-12-13) shrinks: one pass fills the 90
            `Names:` lines; one reorders the time and media READMEs' headings (~100);
            the test-file rule narrows to "no generic file name, the ctest target starts
            with the component" (~15 held, not 138); `check_release.py --findings`
            prints the ratchet JSON and `--prune` drops only fixed entries.
      - [ ] A decision record that retires a concept lists the retired phrases on a
            `Retires:` line, and `tools/decisions.py check` fails on a new hit outside
            history (`plan/history.md`, `plan/done/`, `plan/reviews/`,
            `plan/self-reviews/`, CHANGELOGs). Three "cannot be armed" texts survived
            0093's sweep. Also settle whether the Governs check covers `plan/`.
      - [ ] `tools/check.py gate` picks a platform's preset from its directory name
            (`cmd_gate`), so `platforms/rpi-3b` and `rpi-zero-2w` default to
            `kvm-x86_64`, where they don't build; read the registry's presets instead
            (the C7 worker, from the code; `add-board` says to pass `--presets` until
            then). A test with a board platform proves it.
      - [ ] `deps` without a configure: `cmake_tests.py` reads each component's `KIND`
            and `DEPS` from `vtr_library(...)` in the CMake files, so `check_deps.py`
            needs no manifest; until then, the tree-only checks run before the
            reconfigure (the deps worker: 75 s per CMake-touching merge).
      - [ ] `tools/indexes.py declare REPORT PREFIX`, so a new review's `Index:` line is
            one command (84 Read/Edit calls for 42 reports, 2026-12-13).
            Repeated by the M5 prototype review self-review (2026-12-20): extend
            existing index validation with a diagnostic for declared finding IDs
            missing indexed headings, including inline plausible findings, where
            they can be distinguished from ordinary references.
      - [ ] `tools/decisions.py`: exempt the area READMEs (`libraries/<area>/README.md`)
            from the Governs rule as it exempts the top-level indexes, then restore their
            decision citations; read the working tree, or warn on untracked files (it
            passed before a commit and found 29 problems after).
      - [ ] `.clang-tidy`'s `HeaderFilterRegex` names `drivers/`, which does not exist,
            so tidy never reports in `hal/` headers: name `hal/` and ratchet the backlog
            it surfaces.
      - [ ] B15's tidy half: a full `readability-non-const-parameter` run against a
            fresh compile database, then enable it; a sampled `tidy_size.py` that refuses
            a stale database; `source_lint.py --survey CHECK [N]` for tuning a check.
      - [ ] `docs_check.py` flags placeholder tokens (`TIDY_RESULT`) left in plan files.
      - [x] `mutate.py`: `--check --compile` (each mutant's file compiled alone), a
            per-entry `preset` so QEMU entries get the test's verdict, flushed `--spec`
            output, and `--union` for merging specs. Done 2026-12-14: `--compile` (with
            `--check`, only the compile), `--union SPEC [OTHER...]` (a conflicted spec's
            two sides too); the per-entry `preset` and the flush were already there.
      - [x] `mutate.py` runs each distinct oracle once on the unmodified tree and refuses
            the run when one fails (the 13h tool batch's self-review: a failing oracle
            made "18 of 18 killed"). Done 2026-12-14; `--no-baseline` skips it.
      - [ ] `check_release.py` enforces the 15-line Verification limit.
      - [ ] `mutate.py` builds an entry's test target before deciding it is a script
            test, and stops with "test binary not built" rather than building the tree
            and reporting INVALID; `--stale` lists entries whose `from` is gone;
            `--spec F --match TEXT` runs a subset. (Entries whose `from` is gone: done
            by `--check-spec`, below; `--match REGEX`: done 2026-12-14.)
      - [x] A mutation spec entry may be marked as an expected survivor (an unreachable
            branch, with its reason), so `mutate.py --spec` passes on a spec that records
            one (tls has one). Done 2026-12-14: `"expect": "survives"`, reported
            `[survives]`; killed, it fails the run.
            - [ ] Mark tls's survivor (and any other spec's recorded survivors) with it;
                  none was marked in this change.
      - [x] `mutate.py --check-spec`, run by `ci.sh deps`: every entry's `from` occurs
            exactly once in its file (14 http2 entries went stale after a file split
            with nothing to say so). `tests.md`: a spec must still apply after code
            moves. Done 2026-12-14 (with `--since REV` and `--append-to SPEC`); the
            nine stale entries it found (unwind 7, web 1, tls 1) were updated and rerun,
            all killed. Specs under `plan/` (review records) are not checked: 10 entries
            of `plan/reviews/2026-12-12-p13b-sd-lan95xx-mutations.json` are stale.
      - [ ] A file rename moves its entries in all three ratchet files (one tool, not
            hand edits).
      - [ ] `wait.py --cap` defaults to the timeout; `add-board` says a board README has
            the `Names: images ...` line.
      - [ ] `check.py` warns when a preset is unconfigured and says how much it will
            build.
      - [ ] Every `ci.sh` tier ends with a one-line verdict naming the failed stages, so a
            truncated read still shows a failure; `docs_check.py --files F...` for
            text-only work.
      - [ ] `ci.sh deps` skips its build-manifest stages when the diff has no code or
            CMake (211 s for a text-only branch); `check.py list` with no argument says
            how many components it shows (42 of 99).
      - [ ] `check.py test` and `gate` build only the targets the selected tests depend
            on. Label the rpi-3b script tests (`build-target:`); a one-driver worker
            built 2706 targets (939 s) and the whole clang tree (1841 s) for 5 tests.
      - [ ] `size_check.py --headroom COMPONENT`: files at or near their size entry, so
            a brief can say "split first, as a move".
      - [ ] D9: one deadline on the oldest send, re-armed at each completion, in place
            of a timer per slot (about 1 to 1.5 KB per lan95xx device for 16 slots);
            measure `sizeof(device)` before and after for both drivers.
      - [ ] `tools/sessions/stats.py --by-day`, and a count of rule-file loads, for E2's
            "after" numbers.
      - [ ] `tools/decisions.py renumber OLD NEW` and a reserve step for a worker's
            decision number (the timer heap: 0092 to 0093 took about 110 edits).
- [ ] From the RP1 SPI and I²C self-review (2026-12-13): `tools/wait.py` honours
      `--timeout` (it returns after 100 s whatever is given) or documents its cap;
      `mutate.py` counts a mutant stopped by a `static_assert` as killed.
- [x] From the second tool batch's self-review (2026-12-14), before any further
      `mutate.py` feature: split it into a tools/mutate/ package (`apply`, `oracle`
      with the baseline, `compile`, `spec`, `cli`; `tools/mutate.py` stays the entry
      point; `ROOT` and `SAVE` become parameters, as `--at` rebinds them; the 50 entries
      of `tools/tests/mutate_mutations.json` move their `file`); then `--quiet` (only
      lines not `[killed]`, and the summary), `classify()` not reading a timeout line
      quoted in a unittest failure message as the oracle's, and `--check-spec --stats`.
      `tests.md`: a tool's own mutation spec runs its tests under that tool, so its
      environment and verdict markers stay out of the tests' failure messages.
      (Done 2026-12-14: tools/mutate/ with `apply.Tree(root, save)` in place of the
      globals; tests `tools/tests/test_mutate_*.py`, one per module; the spec's 68
      entries all killed.)
- [ ] From the 12d host-options self-review (2026-12-14): `check.py list --tests NAME
      -p PRESET`; `mutate.py` prints the first build error of an INVALID mutant; the
      vtr-worker file says to run emulated cross-preset build-tests first or alone on a
      shared machine (aarch64's `m1_uefi_idle` timed out at load 20); `tests.md` gives
      the `(void)name` advice its own bullet. (The before-and-after `.text` mode is the
      size-delta tool above.)
- [ ] From the 12d web router fixes' self-review (2026-12-14): an image-size delta tool
      against a base ref with a filtered symbol diff (one tool with the Intel NICs' and
      the web-app router's size requests); `check.py test` says when a script test forces
      a whole-preset build; `check.py list` falls back to ctest test names (`list
      m1_uefi` finds nothing today).
- [ ] From the 12d HTTPS-on-host self-review (2026-12-14):
      `lint --format-only` skips deleted paths instead of crashing;
      a `footprint.py diff` gives before-and-after size tables in one command.
- [ ] From the 13j Block devices self-review (2026-12-14): `source_lint.py --headroom`
      shows how close a header is to its ratchet before editing (three headers went
      past their limit); `check.py list --test`; `check.py lint --changed`;
      `mutate.py --check-spec --since main`; a build-test FAIL line shows the failing
      test's time against its timeout and the machine load; a shared `settle` helper in
      async-io's `testing/thrown.hpp` (the catch-and-record pattern is in six test
      files); `tests.md`'s volatile-function-pointer advice narrowed to `noexcept` and
      terminate paths; the vtr-worker file says to configure every build-test preset in
      the background at the start (an unconfigured preset cost 156 s).
- [ ] From the 12d Intel NICs self-review (2026-12-14): tools/footprint/sizes.py
      gives one line per image with `.text`, Berkeley text, data, bss and `.efi` size
      (with the web-app router self-review's `--against REF`); `tools/cmake_tests.py
      --diff REV` lists the ctest names a CMake change added or removed; the decisions
      rule says a citation from outside a record's Governs line extends the line in the
      same commit; `platforms/web-host/uefi`'s `uefi.hpp` templates move into
      `uefi_run.hpp` when the next item adds to it; a brief asking for sizes names the
      measure.
- [ ] From the 13h tool batch 3 self-review (2026-12-14): `ci.sh deps --profile`
      prints each step's seconds (whole-stage times swing about 10 s with load);
      `registry.py --diff REV` prints the components whose namespace regex changed;
      `tests.md` says a parser's mutation entries are written with its tests, one per
      condition.
- [ ] From the 12d web-app router self-review (2026-12-14): `tools/footprint/sizes.py
      --against REF` (before and after sizes in one table); a per-namespace text-bytes
      attribution tool; a test that `compliance.py` and `cmake_tests.py` read the same
      set of ctest names (compliance missed tests in `.cmake` files); the vtr-worker
      file says to take a size baseline before editing anything.
- [ ] From the GCC co_await self-review (2026-12-14):
      - [x] `mutate.py --match` checks the whole spec first (done 2026-12-14: any
            selection, `--match`, `--only` or `--since`, runs `--check-spec` on its whole
            spec first, prints the problems, runs the selection and exits 1; tests
            `test_mutate_cli.py`, 3 entries in `mutate_mutations.json`, killed).
      - [ ] `tools/probe.py --like TARGET` compiles and links one file as a ctest target
            would; `tests.md` names `--check-spec` for a Python tool's spec; the
            vtr-worker file says GCC's bugzilla refuses automated clients; the C++
            expression helpers move from `source_lint.py` (1075 lines) into `cxx.py`;
            the 15 `await-operand` backlog sites are rewritten (none changes its result
            under GCC); `await-operand` reads a lambda with a trailing return type in a
            loop condition as an initializer list (no test).
- [x] From the 13j tls_stream self-review (2026-12-14):
      - [x] `ci.sh deps` checks that every compliance matrix and survey test citation
            names an existing `TEST_CASE` (a text scan, seconds; a renamed netstack test
            broke three rows that only `ci.sh compliance` saw, after the merge). Done
            2026-12-14: `compliance.py cases` (about 1.5 s), sharing `check`'s citation
            parsing; a survey's names also resolve against the `check('...')` names of
            a component's test script (tls's `interop_test.py`, 17 survey rows). It
            found one stale survey citation (`surveys/rfc8446.md` #182), fixed. Tests
            `test_compliance.py`, `test_ci_sh.py`; specs `compliance_mutations.json`,
            `ci_sh_mutations.json`, killed.
      - The open standalone-shortening request moved to the top after the M5 native
        TLS record-adapter review repeated it; it remains open there.
- [ ] From the 12d URI fixes' self-review (2026-12-14):
      - [x] `check_release.py` checks each README "(N cases)" against the test (a stale
            `web_fetch_test` count went unnoticed). Done 2026-12-14 as the `case-counts`
            scan of `readme_checks.py`: a static count of the `TEST_CASE`s in the test's
            linux-gcc sources (`cmake_tests.test_sources`), no binary; README.md and
            tests/README.md. It found `stability`'s stale count (17 for 19), fixed.
      - [x] `tools/tests/test_wait.py` is flaky under load (it failed a gate's deps step
            once and passed on rerun). Done 2026-12-14: the two `--match` tests killed
            their sleepers on a 0.3 s and a 0.5 s timer, which a late interpreter start
            could beat; they now act on wait.py's `[wait]` line.
      - [ ] the decision-record rule says an amendment's items sit under a `## Decision`
            heading for `decisions.py` to number them.
- [ ] From the 12d hello-web self-review (2026-12-14):
      - [x] `cmake_tests.py` names the missing and duplicate tests when the counts differ
            (done 2026-12-14: `difference()`; a name registered more times on one side
            was reported as "same names, another order").
      - [x] `check.py gate` runs `ci.sh deps` first and stops on failure (done 2026-12-14,
            after the format and lint step, before any configure).
      - [x] `registry.py`'s `namespace_of` drops a `testing/` header's namespace only when
            another component owns it (exact, where today a namespace opened only in a
            testing header goes untracked). Done 2026-12-14 (`owners()`); every footprint
            gate's forbid regex on the linux-gcc manifest is unchanged (99 components),
            and so is `namespace_of` of every directory with a CMakeLists.txt under
            libraries/, hal/, platforms/ and examples/ (125, every preset's components).
      - [ ] the virtio transport, virtio-net and PCI device constructors say their
            arguments must outlive them (`headers.md`; it cost three UEFI boots);
            `tests.md`'s "Shared helpers" names where a fake goes when it needs
            dependencies the component under test may not have (`simulation`, as
            `sim_network`); a header moved between components is followed at once by
            `check_deps.py` and the footprint tests.
- [ ] From the mutate split's self-review (2026-12-14): `mutate.py --narrow SPEC`,
      finding each entry's smallest set of killing test files, then narrowing
      `tools/tests/mutate_mutations.json` at its next full rerun (about 9 minutes loaded
      to about 3); `--union` and `--append-to` keeping the target spec's entry layout
      rather than one line per entry. The brief's `--quiet` and call-text lines are done.
- [ ] From the 12d run-command self-review (2026-12-14): a shared helper in `qemu_run.py`
      that kills a guest still holding a test's forwarded port, for every QEMU test that
      can leak one; the import-by-path and literal-scratch-path brief lines are done.
- [ ] From the 12d web coroutine handlers self-review (2026-12-14): `frames.py budget`
      writing budgets (done 2026-12-14: `budget SPEC BINARY KEY`), and specs covering
      several binaries; a standalone build of one
      component in `check.py` (GCC's `-Wmismatched-new-delete` showed only there and cost
      two six-minute gates; `build/standalone/<name>` takes about 40 s). The brief's
      lint-every-new-file line is done.
- [ ] From the 13j E8 Streams self-review (2026-12-14): `hal/arm/tests/mutations.json`'s
      three failing entries: the `pl011.hpp` "transmit interrupt masked" mutant does not
      build (it drops `more`'s only read; write `(void)more;`), and the two
      `hal/aarch64/src/machine.cpp` QEMU entries (SPI enable, level SPI re-enable)
      survive, needing an oracle that sees the interrupt (a checked device-interrupt
      count in every demo mode, or `bind_irq` against a GIC model) and a check that
      `--cmd` rebuilds the image from the mutated file; a deterministic test for a send a
      requested cancel cuts short (uring's `cancel_asked`); a shared test helper
      recording a thrown code (about 60 lines repeated in four test files); a script
      listing a function's call sites; `no_shell_edits.py` letting a write into the
      scratchpad through (the `errors.md` audit rule is done). `mutate.py --since` and `--check-spec` and `build-test --keep-going`
      are filed above.
- [ ] From the 12d web router self-review (2026-12-14):
      - [x] `tools/cmake_tests.py` keeps empty list items as CMake's `list(LENGTH)` does
            (done 2026-12-14: `list()`, `foreach(IN LISTS)` and `if(IN_LIST)` keep
            them; an unquoted expansion still drops them, as CMake does).
            - [ ] `web_refused_expect`'s item 0 (`"compiles"`, a workaround) may now be
                  `""`, with its comment; web was another worker's then.
      - [ ] a callgrind script counting instructions per operation, so a busy machine
            still gives usable ratios; `check.py lint --component` covering committed
            files; the short-name lint reading a lambda in a struct's base list as a
            one-letter member; a note in the footprint rule that sanitizer builds link
            their own `operator new` and static initializers, so a hosted gate forbids
            only the component's own symbols.
- [ ] From the 13j E8 redesign-core self-review (2026-12-14):
      - [x] `mutate.py --spec F --check` (every `from` validated without building) and
            an `"expect": "survives"` field reported with exit 0 (done 2026-12-14).
      - [ ] `check.py tidy FILE...` (tidy on the translation units that include a
            header, before the gate); `check.py users NAME` (callers of a type grouped
            by component); `source_lint.py --since main`; `check_release`'s
            `config-valid` ratchet keyed by component and struct, not header path;
            `errors.md` or `tests.md`: a lease-released check in a handler holds the
            lease in an object outside the `try`.
- [ ] From the 12d URI and arenas self-review (2026-12-14; the source_lint brief line
      is done):
      - [x] `mutate.py --check-spec` (entries whose `from` text is gone) and `--since
            REV` (done 2026-12-14).
      - [ ] `check.py test` warns when the selected tests build the whole tree; one
            `vtr::alloc::detail` namespace only (a second clashed with `pool.hpp`'s
            inline one); the new-library skill builds `-k` after a change to a widely
            included core header, before the gate.
- [ ] From the 13j E7 elision self-review (2026-12-14):
      - [x] `frames.py check --propose` (measured plus 64, rounded up to 64) and
            `ci.sh build-test --keep-going` (done 2026-12-14).
      - [x] `frames.py list --instances` and `list --nested` (done 2026-12-14; `--nested`
            marks a callee nested N times in one frame `xN`).
      - [ ] A scan listing every test that reads an allocator's counters, run before changes to `coro` or the
            allocators; tools/bench/ab_bins.py alternating two saved binaries under the
            lock and printing the before/after table with the load; the `measure`
            skill's busy-machine fallback (once at the current load, both sides
            alternated, provisional, a rerun item); `code.md`: an elided callee lives
            as long as its caller, so size frame pools from spawned roots; briefs that
            fence off a component say what to do when a change there is unavoidable;
            the shell-edit hook resolving a `$VAR` that names the scratchpad.
- [ ] From the 13j E8 boundary self-review (2026-12-14):
      - [x] `ci.sh deps` fails on `-fno-exceptions` or `-fno-rtti` set outside `cmake/`
            (done 2026-12-14: `tools/check-deps/exception_flags.py`; the barrier asm
            check and the http-parser comparison dropped the flags, and the root
            CMakeLists.txt's no-table frame carries `exceptions-off:` with its reason);
            `frames.py diff BEFORE AFTER`; `mutate.py --append-to SPEC`.
            - [ ] `benchmarks/compare/http-parser`'s recorded numbers were taken with
                  exceptions off; the next run of it records them with exceptions on.
      - [ ] `check.py lint` runs check_release's test-file naming rule.
- [ ] From the 13j E7 self-review (2026-12-14): `tools/bench/collect.py --filter` (the
      measure skill says it passes one through; it has none) and `--compare`;
      tools/tree_at.py; a `frames.py elided` report of which callee frames were elided
      (done 2026-12-14: `frames.py elided BINARY [REGEX]`).
- [ ] From the 13j E6 self-review (2026-12-14): tools/size/image_sizes.py with
      `--compare`; tools/footprint/runtime_bytes.py; `ci.sh build-test --fresh P...`;
      each toolchain file sets a `VTR_ALLOC_MAX_CPUS` CMake variable so the
      cxxabi-state gate stops parsing `CMAKE_CXX_FLAGS`; the merge-worker skill says a
      brief that sets a check's criterion cites the probe it came from, and names which
      gates have numeric baselines.
- [ ] From the RP1 PWM, I²S and ADC self-review (2026-12-14): `check_release` reads
      untracked, non-ignored files too (or the gate warns first about untracked files);
      `mutate.py --spec F --match REGEX` (done 2026-12-14); a `ci.sh finish` runner for the report-time
      checks with one summary line each; `designware_i2s_test.cpp` (774 lines) split.
- [ ] From the 13j E5 self-review (2026-12-13): tools/unwind/show_frame.py (one
      function's prologue with its decoded exidx or CFI); `map_sizes.py` promoted from
      `research/cxx-exceptions-rtti-noos/` to `tools/footprint/`; `mutate.py --spec F
      --validate` lists entries whose `from` doesn't match exactly once (done
      2026-12-14 as `--spec F --check`); a tidy failure
      on a cross-only source names `TIDY_CROSS`.
- [ ] From the 13j E4b self-review (2026-12-13): `mutate.py` reports each mutant's
      result as it finishes and has a mode that builds every mutant before running any
      (done 2026-12-14: each line is flushed as it lands, and `--compile` compiles each
      mutant's translation unit first; it does not link or build the test);
      `check_deps`'s refusal of a quoted include in `libraries/` says to move the header
      to `include/vtr/<name>/detail/`.
- [ ] From the 13j E4 self-review (2026-12-13):
      - `mutate.py` gets a compile-only pre-pass, so a mutant that doesn't build shows
        up in seconds (done 2026-12-14: `--compile`; a header's mutant in a partition
        entry: 4 s; on in every run since 2026-12-15, `--no-compile` to skip);
      - tools/footprint/by_library.py, a library's share of an image from the link
        map;
      - `check.py lint` routes tidy for a source missing from linux-clang's compile
        database to a preset that has it, replacing the `TIDY_CROSS` entries;
      - the new-library skill: boot a one-throw (or one-call) smoke image before
        writing host tests around a hand-built input format;
      - a tests rule: a check that only matters on 32-bit gets a 32-bit oracle where
        one exists, rather than a recorded survivor;
      - an upkeep pass renames the project accessors named `value()` (gpio, bcm2835,
        rp1, the gpio sim, buffer, sync) and empties the `value-call` backlog in
        `tools/lint/ratchet.json`.
- [ ] From the RP1 GPIO self-review (2026-12-13): the two GPIO asm-check scripts
      (`hal/bcm2835/tests/gpio_asm_check.py`, `hal/rp1/tests/rp1_gpio_asm_check.py`)
      become one parameterized tool; `mutate.py --append` records an entry only
      after it ran and was killed (done 2026-12-14 as `--append-to SPEC --why TEXT`).
- [ ] From the RP1 endpoint self-review (2026-12-13):
      - a tests rule and a lint pattern against `.error() ==` on a result that may
        hold a value (undefined; it hid a surviving mutant). Use `error_or(...)`;
      - a constant that rests on another OS's driver behaviour rather than a public
        specification carries `// unverified: <source>`, so phase 15's checklist is a
        grep; hal/rp1's clocks and block constants get the tags first;
      - a fuzz seed generator lives in its component's `fuzz/`, never the scratchpad;
      - once `mutate.py` can check specs without building (it can since 2026-12-14:
        `--check-spec`), remove the parameter aliases in
        `hal/rp1/include/vtr/rp1/detail/chip.hpp` kept only for stable `from` text.
- [ ] A build directory notices a changed toolchain file. A configured tree keeps its
      old toolchain flags until `cmake --preset P --fresh`, so after 13j E2 changed
      the freestanding toolchains, about 20 `*_unwind_tables` tests failed in a stale
      tree (found by the RP1 endpoint worker, 2026-12-13). `cmake/vtr.cmake` records a
      hash of the toolchain file and fails configure, naming `--fresh`, when it
      differs.
- [ ] From the 13j E2/E3 self-review (2026-12-13): `mutate.py --only N`; `mutate.py`
      sets `PYTHONDONTWRITEBYTECODE` for its oracles (a stale `.pyc` let a mutant keep
      running after its restore) and deletes the restored file's `.pyc` on restore, for
      a `--cmd` oracle that resets its environment (the interrupt-hook self-review: a
      same-size mutant of `footprint.py` failed five gates) (both done 2026-12-14; the
      `.pyc` is also deleted when the mutant is written); `tools/bench/collect.py --wait`; `check.py gate`
      stops at its first failed build; a tests rule that a bound's test states the
      number, not the constant.
- [ ] From the exfat benign-sets self-review (2026-12-13):
      - specifications are cited from their verbatim text, not a fetched summary: a
        rule in `.claude/rules/` for protocols and file formats, and a kept copy with
        its provenance (Microsoft's exFAT specification is Markdown in its win32
        docs repository) under research/;
      - a tools/size/headroom.py reporting the lines left under each ratchet and size
        entry (`source_lint` and `size_check` say `[ok]` at exactly the limit);
      - `--prune` takes a path, so it lowers only the entries a change touched;
      - `mutate.py --at REV`, to show a surviving mutation predates a change (done
        2026-12-14: a worktree of REV kept in `build/mutate-at/`);
      - a `repair_report::misplaced_removed` counter in exfat, and one `classify()`
        for its scan, with D3.
- [ ] From the F6 findings' self-review (2026-12-13):
      - `libraries/platform/acpi/fuzz/tables_fuzz.cpp` copies its input into a global
        16 KiB buffer, which hides an over-read inside it: copy to a heap buffer of
        exactly the input's size (the rule is in `.claude/rules/tests.md`, "Fuzz
        targets");
      - the fat and exfat checkers' `marked()` and `mark()` are safe for any cluster
        number, not only for callers that checked first;
      - a tools/fuzz/seed.py that writes binary seeds, since Write cannot;
      - a preset per entry in `mutate.py` specs (an ASan-only mutation needed `cmd`)
        (done: an entry's `"preset"`; `--check-spec` looks its test up there);
      - briefs name the gates already failing on main.
- [ ] From the caller-arenas self-review (2026-12-13):
      - `mutate.py --check-specs`, run in `ci.sh deps` with no build: each entry's
        `from` occurs exactly once in its file, its test is registered, and its filter
        matches a test case (three entries on main had gone stale through reformats
        and a move). Done 2026-12-14 (`--check-spec`, the test and filter from
        `tools/cmake_tests.py`); it found the three QEMU entries of
        `platforms/rpi-3b/tests/mutations.json`, which now name their preset;
      - `mutate.py` and `check.py build` refuse to run while the other holds the same
        checkout; `.claude/agents/vtr-worker.md` says why (a clang tree build was lost
        to a mutation run on the same sources). It also says: find callers with grep,
        not a tree build, and run `check.py lint` before a gate;
      - http2's frame-by-frame test peer moves into its `tests/harness.hpp`.
- [ ] From the F6/F10 self-review (2026-12-13). A heap overflow in `fat` went unseen
      because no tier anyone runs includes ASan:
      - `ci.sh inner NAME` also runs the component's tests under linux-asan (`fat_test`
        takes 8 s there);
      - the outer tier runs linux-asan (265 s of ctest wall time at `-O1`) when its
        prebuild keeps that tree built; otherwise record why not;
      - done (2026-12-13, the F6 findings' fix): `ci.sh build-test` runs `run.py
        ctest`, which fails on an empty selection and passes `--no-tests=error`;
      - a tools/perf/ctest_times.py that sums and compares ctest logs;
      - `.claude/agents/vtr-worker.md`: code moved to a new file must pass `source_lint`
        (ratchet entries don't move with it); build only the targets a measurement
        needs, not the whole tree;
      - the six per-target `-O2` overrides: `sync_rings_test`'s goes after one ASan
        and TSan check; the five GPSDO and clock tests get scenarios that fit about
        20 s at `-Og`, with the long versions labelled `long`.
- [ ] From the load-failures self-review (2026-12-13):
      - a reproduction stop rule in `.claude/agents/vtr-worker.md`: about 30 runs under
        the condition that failed (named in the brief), plus one harsher condition;
        then record the non-reproduction and add diagnostics so the next failure
        explains itself;
      - a new tools/repro.py: a loop runner that keeps every run's log and records the
        load;
      - `qemu_run.Guest` dumps the QEMU monitor state before killing a guest on
        timeout (opt-in by an environment variable);
      - `qemu_run.output_file()` listed in `.claude/rules/tests.md`'s shared helpers.
- [ ] From the web minimal-API research self-review (2026-12-13):
      - `qemu_run.py` stops as soon as `--expect` matches: a 13 s boot took 32 s of
        wall time;
      - `check.py lint --format-only` formats C++ under research/ too, so probes can be
        formatted without `clang-format -i`. Then format research/web-minimal-api/;
      - `research/FORMAT.md` says how a `file:line` that a sub-agent read is checked
        before it is cited (the planned `cite_check.py`, or re-reading);
      - split research/web-minimal-api.md before 12d's routing item starts: the
        design (about 600 lines), prior art, and measurements;
      - a symbol-size tool that demangles GCC's names, and a compiler-by-flags matrix
        mode for `tools/probe.py`.
- [ ] From the http frames self-review (2026-12-13):
      - `frames.py check` warns when one callee's frame is nested more than once in
        a caller's frame (HALO per call site; the DWARF has the nested frames);
      - `tools/perf/lock.py` refuses, or gives an estimate, when the load stays high.
        The `measure` skill sets a cut-off, after which the measurement is recorded
        as a gap instead of waited on (15 minutes were lost at a load of 9 to 17);
      - `check.py lister TEST`: compares the deps lister with ctest for one test,
        without running a gate. `.claude/rules/cmake.md` lists the CMake variables
        the lister understands;
      - a registry query listing the namespaces a component owns and the header that
        opened each (a forward declaration of `vtr::alloc` once made `http` own it).
- [ ] From the 12d error-handler self-review (2026-12-14):
      - [x] a footprint gate can fail on size (`--max-text`), not only on symbol names,
            so a change to a shared header that grows every program is caught (the
            `raise` hook added 1 to 1.6 KB to programs that never opted in, and no gate
            saw it); the text-delta before and after is `footprint.py diff` above.
            `footprint.py check --max-text BYTES` bounds an image's `.text` sections,
            `--max-text REGEX=BYTES` the code symbols a pattern matches
            (`tools/tests/test_footprint.py`, mutations in
            `tools/tests/footprint_mutations.json`).
            - [ ] No gate passes it yet: a `--max-text` budget on a program that opts
                  out of the `raise` hook (hello-web's images, an example's), set from
                  its measured `.text` plus a margin. The images were off limits to
                  this worker and a budget needs them built.
      - [x] `check.py build` takes comma-separated targets, as `check.py test` does
            (`tools/tests/test_check_build.py`; mutations in `check_mutations.json`);
      - the web tests' run-loop fixture, now copied four times, is extracted (with
        12d's run-loop item).
      The vtr-worker brief: measure what an opted-out program pays while choosing a
      design, not after it lands.
- [x] From the 13h storage-splits self-review (2026-12-14):
      - [x] tools/footprint/symdiff.py: a per-symbol size delta of two builds of one
            image, names folded, the check a split runs (or `footprint.py diff
            --symbols`). Landed as `footprint.py diff A B --symbols [--top N] [--ignore
            REGEX] [--same]` (`tools/tests/test_footprint.py`, `SymbolDiff`; mutations
            in `tools/tests/footprint_mutations.json`); `.claude/rules/headers.md` names
            it as a split's check.
      - [x] `tools/lint/move_entries.py`: moves ratchet, size-exception and
            mutation-spec entries with the code they name when a body moves to another
            file. `--from OLD --to NEW [--dry-run]`, decided by what each file yields
            now; `.claude/rules/headers.md` names it for a split
            (`tools/tests/test_move_entries.py`; mutations in
            `tools/tests/move_entries_mutations.json`).
            - [ ] Not yet run on a real split: the next header split is its first use.
      - [x] `check.py list --exact NAME`, and `size_check.py --prune --paths P...` so a
            prune leaves other components' entries alone (`tools/tests/test_check_list.py`,
            `tools/tests/test_source_lint.py`; mutations in `check_mutations.json` and
            `source_lint_mutations.json`). The vtr-worker file's "run every test" line
            uses `--exact`.
            - [ ] `source_lint.py --prune` is tree-wide still; a `--paths` for it is
                  open.
- [x] From the 13h driver-splits self-review (2026-12-14), more split tooling (two
      workers asked; before the remaining headers):
      - [x] tools/lint/split_header.py: moves a header's out-of-line bodies to
            `detail/<file>_impl.hpp` without `inline` on templates, then calls
            `move_entries.py` (landed above) for the specs and lint findings. Landed as
            `split_header.py HEADER [--dry-run] [--keep-short N]`; it refuses what it
            cannot move safely and names the reason (`tools/tests/test_split_header.py`,
            whose fixture compiles and runs the same before and after; mutations in
            `tools/tests/split_header_mutations.json`). `.claude/rules/headers.md` names
            it as the split procedure. Tried in a scratch copy on fmath.hpp, e1000
            nic.hpp, servo two_dac.hpp and http client.hpp: each split header compiled
            with its component's tests (g++-14 `-fsyntax-only`).
            - [ ] Not yet used on a committed split, so its output has not had a
                  footprint diff. Formatting is left to `check.py lint --fix
                  --format-only`.
            - [ ] A `constexpr` function the rest of the header uses stays in place, so
                  fmath.hpp would go from 1,047 to 646 non-blank lines, 53% bodies, and
                  stay over the limit. Splitting it needs the dependent declarations
                  reordered by hand.
            - [ ] Members of non-template classes keep their bodies (the rule allows
                  it). Moving them to `src/` is by hand.
      - [x] `footprint.py diff --symbols` against a revision (`--base REV`), building the
            base in its own directory. Landed as `footprint.py diff --symbols --base REV
            TARGET [-p PRESET] [--workdir DIR]`: a git worktree and build directory under
            DIR, removed after, and a build here (`tools/tests/test_footprint.py`,
            `BaseDiff`, with git, check.py and ninja mocked; mutations in
            `tools/tests/footprint_mutations.json`).
            - [ ] Not yet run against a real build (this worker built no C++): its first
                  use is the next header split.
      - [x] `check.py gate A,B,C`, several components in one call. Lint, `ci.sh deps`
            and the freestanding link probe run once; each component's tests, release
            and standalone steps run for each, with a verdict line per component
            (`tools/tests/test_check_targets.py`, `GateSeveral`; mutations in
            `tools/tests/check_mutations.json`). Not yet run on real components (no
            build here).
- [ ] From the 13h tools-batch-4 self-review (2026-12-14):
      - [x] a duplicate-aware ratchet diff (tools/lint/ratchet_diff.py; a set difference
            once dropped a repeated item), and `source_lint.py --record FILE...` to put
            backlog entries back without hand-written JSON. Landed: `ratchet_diff.py
            [--base REV] [--head REV] | --files OLD NEW`, and `--record [--checks A,B]
            FILE...`, which prints its changes in the same form
            (`tools/tests/test_ratchet_diff.py`, `test_source_lint.py`; mutations in
            `tools/tests/ratchet_diff_mutations.json`).
      - [x] `mutate.py --spec A,B,C` with one summary. One baseline over all the
            specs' oracles, entries labelled `SPEC#N`, `--match`, `--since` and `--check`
            across them; `--only` refused with several (`tools/tests/test_mutate_cli.py`;
            mutations in `tools/tests/mutate_mutations.json`);
      - [x] `check.py build`'s still-dirty check covers custom steps (the `.efi` post-link
            step), not only compile and link. The `.efi` and ESP are POST_BUILD commands,
            part of the link step the check already covered; it now also fails on a
            custom command's output that `ninja -d explain` finds missing, older than an
            input or built by another command line, and leaves out one dirty only after
            an always-run target (`tools/tests/test_check_build.py`, a fixture
            build.ninja run by ninja; mutations in `tools/tests/check_mutations.json`).
            Run read-only on main's linux-gcc and kvm-x86_64 trees: no custom output
            flagged;
      - [x] `move_entries.py` takes several destination files in one run: `--to NEW
            [NEW...]`, each taking in turn what it yields (`tools/tests/test_move_entries.py`;
            mutations in `tools/tests/move_entries_mutations.json`);
      - `size_check.py` uses source_lint's parser (`cxx.Source`) instead of its own
        scanner. Not done: the two scanners disagree tree-wide, and most of the
        differences are `cxx`'s errors, not size_check's. Over the 1,494 tracked sources
        (2026-12-14), size_check finds 396 bodies `cxx.declarations()` does not, `cxx`
        126 the other does not, and 4,786 shared bodies get different names. Four
        over-limit sets differ. `cxx` misses three `extern "C"
        LLVMFuzzerTestOneInput` bodies over the limit (netstack's `stack_input_fuzz`
        and `stack_input6_fuzz`, tcp's `connection_fuzz`): it reads `extern "C" int f()
        {` as a linkage block, then counts the lambdas inside as functions. It also
        reads `libraries/storage/fat/tests/fat_test.cpp` from line 83 to 1,319 as one
        function. Other misses: a member with a trailing `requires` before its body
        (bcm2835 `gpio.hpp`'s `poll`), the members after some constructors with
        brace initializers (`examples/web-app/app.hpp`), and `TEST_CASE` names without
        their literal (size_check keys `exceptions.json` by them). The comparison
        script is not kept; it set `size_check.functions()` against
        `cxx.Source.declarations()` per file.
        - [ ] Fix `cxx`'s scanner first (`extern "C"` function heads, a trailing
              `requires`, `TEST_CASE` names with the literal, the fat_test misparse).
              Then re-prune source_lint tree-wide, since its findings change, and
              compare again;
      - [x] phase files cite the command that counts a backlog, not a hand-written count
            (the header count read 32, 24 and 30 in one day). `tools/lint/backlog.py
            [CHECK...] [--rev REV]` counts every ratcheted backlog (source checks, size,
            README scans) (`tools/tests/test_backlog.py`; mutations in
            `tools/tests/backlog_mutations.json`); the open backlog sub-items of this
            phase and 13j's `value-call` cite it. Counts recorded as history in ticked
            items are left as they were.
      The lead's brief: a fix to what a check sees lands before work that prunes
      against it, and a scanner fix re-prunes tree-wide, never one component.
- [ ] From the 13h split-tooling self-review (2026-12-14):
      - `split_header.py --try`: after the split, in a temporary copy, compiles the
        header's test sources and reports what moved and the line counts;
      - `mutate.py --check-spec --touching FILE...`: the specs in other components that
        quote an edited file (a `split_header` spec quoted `move_entries.py` and only
        `ci.sh deps` found it stale);
      - tools/lint/scanner_diff.py: the size_check-against-`cxx` comparison above, kept,
        for when `cxx` is fixed;
      - `split_header.py` reuses `cxx`'s declaration scan instead of its own (six scanner
        bugs came from the rebuild);
      - `test_check_build.py` runs real `ninja -n -d explain` on its fixture, so a change
        in ninja's wording fails loudly;
      - a kernels mode in `split_header.py` (refused `constexpr` bodies to a
        `detail/<file>_kernels.hpp` included first), only if more of D7's headers are
        like fmath; fmath itself splits by topic (`.claude/rules/headers.md`).
- [ ] From the exception-traces research self-review (2026-12-14):
      - `probe.py --callgrind`: instructions per iteration of a marked loop, which load
        does not change;
      - tools/footprint/symbols.py: an image's symbol-table size (raw and front-coded);
      - `check.py lint --format-only` reports untracked files it skips, and
        `decisions.py check` lists the records it read new since main;
      - `research/FORMAT.md` says how to cite a web source read through a subagent.
- [ ] From the 12d throw-capture self-review (2026-12-14):
      - `check.py build -p PRESET` with no target refuses unless given `--all` (a worker
        lost 17 minutes to a whole linux-clang tree build when it wanted one test);
        CLAUDE.md's line already says to name targets;
      - `mutate.py --check-spec` takes the `A,B,C` list form `--spec` takes;
      - `probe.py --compile-like TARGET FILE --include-first DIR`: one file recompiled
        with a target's flags against another header;
      - `ci.sh build-test --show REGEX`: the named tests' verdicts and times per preset;
      - the vtr-worker first-build step runs `check_release.py` for the component (its
        test-naming rule failed a first gate).
- [ ] From the 12f decision-0106 self-review (2026-12-14): `tools/probe.py --cxx
      both` (one call, g++-14 and clang++-20, both results), and a tool that fetches one
      RFC section and quotes it verbatim (tools/rfc.py RFC SECTION; a second fetch was
      needed for RFC 9110 9.3.6).
- [ ] From the network-headers split self-review (2026-12-14):
      - `footprint.py diff` compares every image of a preset against a base build
        directory in one run, and ignores the throwaway-credential arrays that each
        configure regenerates (`web_app::credentials::intermediate`, `leaf`);
      - `move_entries.py` takes several `--to` files in one run (a split into two
        detail files printed STALE for entries the second run moved);
      - `check.py syntax HEADER`: `-fsyntax-only` on every translation unit that
        includes a header, from the compile database, without ninja (forks' syntax
        checks took about 15 minutes each at load 22 to 31);
      - `docs_check.py` takes file paths, to check only what a change touched.
- [ ] From the 13j Packet devices self-review (2026-12-14):
      - `check.py test` passes a case filter through to a test run inside a network
        namespace wrapper (the TAP tests);
      - [x] `check.py lint` runs `mutate.py --check-spec` on the specs of the components
            a change touches, so a moved `from` line is found before the mutation run.
            It checks a changed spec and every spec with an entry quoting a changed
            file (`tools/tests/test_check_lint.py`; mutations in
            `tools/tests/check_mutations.json`); about 2 s when specs are touched.
      - [x] `ci.sh build-test` reruns a QEMU test that timed out alone and reports a
            timeout that passes alone as a load timeout, apart from failures. When
            every failure of the run is a `qemu`-labelled test's timeout, `run.py
            ctest` reruns each alone; one passing is a `load timeout (passed alone in N
            s)` line under the preset's `[ok]`, one failing alone fails it. A run with
            any other failure is left as it is (`tools/tests/test_ci_labels.py`,
            `LoadTimeouts`; `tools/tests/test_ci_sh.py`, `LoadTimeout`; mutations in
            `check_mutations.json` and `ci_sh_mutations.json`).
            - [ ] The outer and last-line tiers' preset stages (`stage_preset`) do not
                  rerun a timed-out QEMU test alone; only `build-test` does.
      - the caller census before a family conversion is `check.py users NAME` above;
        the vtr-worker brief for a conversion asks for it first.
- [x] From the owner (2026-12-14): plan What's left. `tools/plan.py left [PHASE...]
      [--milestone M] [--depth N] [--ids]` lists each open phase file's open items with
      counts, in the status table's order; `write` regenerates `PLAN.md`'s generated
      "What's left" section (one line per open phase with its counts and first three
      open items; a "Not started" status row over ticked items marked); `check`, in
      `ci.sh deps`, fails on a stale section and on a phase file in `plan/` with no
      open item. The generated-block markers moved from `indexes.py` to
      `tools/generated_block.py`, shared by both. Tests `tools/tests/test_plan.py`;
      mutations `tools/tests/plan_mutations.json` (25, all killed).
      - [x] plan/phase-13b-emulated-devices.md has no open item: a stub whose body is
            in `plan/done/`, kept by its own text until the last line and the M5
            review, which "Closing a phase" now replaces. Its close is the owner's to
            approve; until then `plan.py check` lists it in `WAITING`
            (`tools/plan/report.py`) and prints a note. Closed on 2026-12-14 (the
            owner): the stub removed, `WAITING` emptied.
      - [x] Status rows that say "Not started" over ticked items (12d, 12f, 13g, 13h,
            13j at this commit): the lead's sentences to update; the section marks
            them, and `plan.py check` notes them without failing. 13h, 13g and 13j
            rewritten at the merge (c3fd4f9c); 12d and 12f were no longer flagged.
      - [ ] From its self-review: `plan.py check` also notes "Done" and "Started" rows
            that disagree with the counts; `left --ids` takes the review-id prefixes
            from `indexes.py`'s report declarations, so only real ids are listed.
      - [ ] From the reorganization self-review: `plan.py sections PHASE` (open and
            ticked per heading); `plan.py find "FIRST LINE"` (wanted twice: the 0108
            self-review asked for it as `show`, after its item moved mid-task) (an item's phase, parents
            and open sub-items; done 2026-12-15, `tools/plan/move.py`, tests
            `tools/tests/test_plan_move.py`); `plan.py moves FILE` (a proposal's anchors unique, and
            each phase's count after its moves).
- [ ] Research tooling, from the three research self-reviews of 2026-12-13:
      - tools/research/fetch.py (new): downloads files at a pinned revision and keeps
        a manifest of what was fetched;
      - tools/research/pdf_text.py (new): text from a PDF, with its columns kept
        apart, because `pdftotext` interleaved a paper's two columns into a wrong
        section number;
      - tools/lab/host_caps.py (new): which kernel modules, device nodes and test
        peers (hostapd, btvirt, `mac80211_hwsim`, `/dev/vhci`) this machine has;
      - docs_check checks that `research/README.md`'s table stays sorted by path;
      - tools/research/cite_check.py (new): each `file:line` cited from another project
        checked against a local checkout at its pinned commit. Two research documents
        had citations written from notes, and both had them wrong;
      - an inspect mode for `qemu_run.py` that runs `info qtree`, `info mtree` and
        `info registers` on a machine.
- [ ] tools/qemu/qemu_caps.py (new), over QMP: a device's options and a CPU model's
      properties for the pinned build. `-cpu host,help` prints no `hv-*` properties,
      so the research worker had to grep QEMU's source for them.
- [ ] From the plan reorganization self-review (2026-12-14):
      - [ ] tools/plan/split.py (its scratch split and verify scripts promoted): moves a
            fully ticked subtree to `plan/done/` with its stub, verified by a line
            multiset, writing into the checkout as `plan.py write` does;
      - [x] tools/plan/move.py: a labelled, word-for-word move of an item (by first line)
            to a phase's section, with the "From phase N, <old parent>:" bullet (with
            `plan.py find`, asked for three times now). Done 2026-12-15 as `plan.py move`
            and `plan.py find` (one entry point beside `left` and `write`, sharing
            `tools/plan/items.py`'s parser): a dry run unless `--write`, the moved lines
            checked as a multiset, a move refused when it changes an id between fixed,
            placed and not cited; tests `tools/tests/test_plan_move.py`, mutations
            `tools/tests/plan_move_mutations.json`.
        - [ ] `move --write` leaves `tools/plan.py write` and `tools/indexes.py write
              reviews` to the caller (it prints them); a move into a section ending in
              a fenced block, or whose item holds one at its own indentation, is
              untested.
      - [x] `tools/indexes.py diff REV`: each review id's state before and after, so a move
            that changes an id's state shows before the commit. Done 2026-12-15 (plan/
            read at REV by `git archive`; only changed ids printed, a report on one side
            in one line); tests `Diff` in `tools/tests/test_indexes.py`.
      - the owner's call, not a tool's: `tools/hooks/no_shell_edits.py` judging an
        inline script's write target rather than its use of `open` (it blocked a
        read-only script writing only to the scratchpad, and 4,200 verified lines went
        through Write by four helper agents, about 400k tokens). Loosening the guard
        needs the owner's approval.
- [ ] From the 13j T4 interposition self-review (2026-12-14):
      - `footprint.py diff --base` prints the text, data and bss of both builds, not
        only the delta;
      - hello-web's twin prints the response page when a page check fails (the
        linux-clang failure had two causes that one printed page would have shown;
        the worker paid for a second worktree and a print edit instead);
      - `ci.sh build-test linux-clang` took 1770 s, near the outer tier's budget on its
        own (linux-gcc 1028 s): find what makes clang's build twice as slow and
        shrink it.
- [ ] From the 13j E8 sweep self-review (2026-12-14):
      - tools/census.py CONCEPT HEADER: what fails a concept, building only the
        targets that include the header (the census built the whole linux-gcc tree);
      - `check.py components --changed --since main`: the changed components, split
        into library code and tests only (20 gates ran for 4 real library changes,
        about 94 minutes);
      - [x] `mutate.py --since` runs its compile check first by default, so an entry that
            doesn't build shows in seconds. Done 2026-12-15 for every run, not only
            `--since` (`--no-compile` skips it); a unit that does not build unmutated
            either leaves its mutant `unchecked` rather than `[INVALID]`.
      - [x] `ci.sh deps` also runs `decisions.py check` (fast; a citation outside a Governs
            line showed up only in compliance). Done 2026-12-15: moved from `compliance`
            to `deps` (about 2 s), not kept in both: `deps` runs first in every tier and
            gate, and the worker brief, `merge-worker` and `.claude/README.md` now say so;
      - code, later: one `bridge_receive` helper for the web-app twin's board bridges
        when a fourth board arrives, and the forked accept test on `in_bounded_child`.
- [ ] From the plan find/move tools self-review (2026-12-15):
      - [x] `mutate.py --since REV` also selects old entries whose `file` changed since REV
            (an old entry turned survivor was caught only by a hand-written `--match`).
            Done 2026-12-15 with the 12g NTP pool entry's `--touching`, as one flag: both
            ask which entries may have a different verdict than at REV, and two flags
            would let a worker pick the one that misses survivors. It selects the
            entries added since REV and those whose `file` or oracle (a `cmd`'s files, a
            test's sources from `tools/cmake_tests.py` and the non-source files beside
            them, else the component's `tests/`) changed since the merge base of REV and
            HEAD; without `--spec`, over every tracked spec (`tools/mutate/since.py`,
            tests `tools/tests/test_mutate_since.py`);
      - code, later: split `tools/plan/move.py` into find and move, and let
        `indexes.plan_citations` take in-memory texts so a move's state check drops
        from about 4 s to under 1 s.
- [ ] From the 12g log self-review (2026-12-15):
      - a `vtr_compile_fail_test` helper in `cmake/vtr.cmake` that gives a
        must-not-compile test its build-target label and include directories (the
        unlabeled `log_refused_*` made `check.py test` build 838 steps), and
        `check.py test` naming the unlabeled tests that force a whole-tree build;
      - [x] `check.py gate NAME --only STEP`, to rerun only the steps that failed. Done
            2026-12-15: `--only STEP[,STEP]` of lint, deps, tests, release, standalone and
            probe; the last line names the steps that ran (`tools/tests/test_check_gate.py`);
      - code, when multicore images use `log`: the drain's 50 ms `remote_poll` becomes a
        cross-core wake (decision 0093).
- [ ] From the 12g display self-review (2026-12-15):
      - `qemu_run.py --firmware` (choose the firmware build), `screen_text.py --crop`;
      - `check.py list --tests DIR`, including the test names a `foreach` generates;
      - [x] `ci.sh` with no arguments prints its usage instead of starting a run. Done
            2026-12-15: it exits 2; `--help` prints it and passes
            (`tools/tests/test_ci_sh.py`, `Usage`);
      - footprint-gate tests carry `build-target:` labels (with the 12g log entry's
        compile-fail helper);
      - code: `%.*s` precision in the hal console formatter; a small shared
        framebuffer-view header so `uefi` stops depending on `text-grid` for two view
        types (before a second framebuffer source exists); a test that
        `screen_text.py`'s palette copy matches `pixel.hpp`'s table.
- [ ] From the 12g event-log self-review (2026-12-15):
      - [x] `mutate.py` takes a lock file and refuses a second run in the same tree (two
            runs collided: one restored the other's live mutant and it crashed). Done
            2026-12-15: a flock on `build/mutate/lock` holding the PID, which the refusal
            names; the kernel drops a dead run's lock, so it is taken over; leftovers are
            restored only under the lock (`tools/tests/test_mutate_cli.py`). A run of an
            older `mutate.py` takes no lock, so it is not refused;
      - `footprint.py diff --base` takes several targets from one build of main;
      - `check.py test --show REGEX` prints matching lines from a passing test's log;
      - the QMP screendump and "wait for the console to go quiet" code move from
        `examples/hello-web/tests/hello_qemu_test.py` into `qemu_run.py`.
- [ ] From the 12g NTP pool self-review (2026-12-15):
      - [x] `mutate.py --touching REV`: every entry whose file or test sources changed
            since REV, run after each merge (with the `--since` item above). Done
            2026-12-15 as `--since REV` with no `--spec` (the plan find/move entry above
            says why one flag); after a merge, `mutate.py --since HEAD^1 --quiet`;
            - [ ] the `merge-worker` skill's post-merge checks name that run (the lead's
                  document; not changed here);
      - [x] `check.py gate` skips the standalone step when the component's CMake files are
            unchanged (4.5 of 12 minutes in `gate ntp`). Done 2026-12-15: unchanged since
            main's merge base, counting the CMake files of every component it requires and
            `cmake/`; `--standalone` forces it (`tools/tests/test_check_gate.py`). Not
            measured on a real gate (no build ran in this batch);
      - the worker brief: build the first unit on linux-gcc and linux-clang together
        (a GCC-only `-Wshadow` error cost a rebuild);
      - code: move `examples/hello-web/sim/ntp_servers.hpp` to `ntp/testing/` before a
        second twin uses it; rename `web::format_status` to `format_time_status`
        (`web_host::format_status` means something else); a test that replaced
        sources show newest first.
- [ ] From the mutate-lock tools self-review (2026-12-15):
      - `mutate.py` checks after a run that the files it mutated are restored and that no
        other tracked file changed, and reports a nested or foreign writer;
      - a shared fixture helper for the `tools/tests/test_mutate_*.py` files that copies
        the tool into a temporary repository and, on timeout, terminates the run before
        killing it;
      - the owner's call: a hook warning on a shell redirect into the scratchpad's root;
      - code, later: the gate code out of `tools/check.py` into its own module the next
        time it changes.
- [ ] From the 12g event-log wiring self-review (2026-12-15):
      - `footprint.py diff --symbols --nonzero`, and a `--mutant` mode, so a zero-cost
        claim (delete the call, rebuild, compare) repeats with one command;
      - `check.py test` prints every failed `CHECK_EQ`'s values in its summary;
      - code: a note on `sim_network::run_until` that it does not advance time to its
        limit when no event is due, or a `run_for` helper.
- [ ] From the 12g NTP offset and RTC self-review (2026-12-15):
      - [x] `tools/testing/src/fuzz_replay.cpp` reports corpus files and edge inputs
            separately and fails on an empty corpus directory (a wrong `CORPUS` path still
            prints "replayed 37"). Done 2026-12-15: `replayed N corpus files and M edge
            inputs`; a path that does not exist, or a directory holding no file, exits 1
            (`tools/tests/test_fuzz_replay.py` builds it with g++-14 against a stub;
            mutations `tools/tests/fuzz_replay_mutations.json`). Every `vtr_fuzz`
            CORPUS in the tree was checked to name a directory with files, but no
            `*_fuzz_replay` test was rebuilt or rerun in this batch;
      - [x] `check.py test --skip-missing`: a test name missing on one preset no longer
            refuses the whole list. Done 2026-12-15: it is left out with a `[skip]` line
            after one configure (`tools/tests/test_check_select.py`);
      - [x] `mutate.py --since main --dry-run` shows per-spec counts before running (one
            spec brought 133 old entries). Done 2026-12-15: `--dry-run` is `--estimate`
            (the 12g (e) entry below);
      - code: one device-tree read-and-parse helper in aarch64-uefi shared by
        `efi_main` and `rtc_seconds`.
- [ ] From the 12g every-version (HTTPS, HTTP/2) self-review (2026-12-15):
      - [x] `check.py test --component-set A,B` runs the tests of several components, only
            those that exist on the preset (three hand lists were wrong). Done 2026-12-15:
            the tests whose CMake files lie in each component's directory
            (`tools/cmake_tests.py`'s `test_dirs`) among the preset's ctest names
            (`tools/tests/test_check_select.py`);
      - [x] `mutate.py` with several `--spec` arguments runs them all or refuses (today the
            last one wins silently). Done 2026-12-15: they add up, as `--spec A,B` does,
            and so do several `--check-spec` (`tools/tests/test_mutate_cli.py`);
      - [x] `footprint.py diff --workdir` creates the directory. Done 2026-12-15
            (`tools/tests/test_footprint.py`, `test_a_missing_workdir_is_made`);
      - `check.py precheck COMPONENT`: clang-tidy's compile-command coverage of each
        changed .cpp and `check_release.py`'s naming rules, in seconds, before a gate;
      - [x] `mutate.py --check-spec` flags an entry whose `why` says it survives but has no
            `"expect": "survives"`. Done 2026-12-15: "Survives:", "(survives: ...)",
            "SURVIVES on", "expected survivor", at the start or after punctuation
            (`tools/tests/test_mutate_spec.py`); the seven entries it found (cortex_m,
            riscv, cxxabi three, unwind two, uring one) got the field, not rerun here
            (their oracles are QEMU images and a load-dependent uring case);
      - code: `https_server`'s four template parameters become one policy struct at its
        next change; base64 and hex writers move to core if a third user appears.
- [x] From the 12g adversarial reviews self-review (2026-12-15):
      - [x] `check.py build --lib COMPONENT`, or `probe.py --link` builds a missing library
            itself (today it needs a ninja target name found in `build.ninja`). Done
            2026-12-15 as `build --lib A,B` (`vtr_<name>`; a header-only one is skipped),
            which `probe.py`'s missing-library message names
            (`tools/tests/test_check_select.py`);
      - [x] `check.py test` filters: say in the usage that they are substrings, not globs.
            Done 2026-12-15, in the docstring and the `filter` help;
      - [x] a helper that turns scratch repro files into a `.patch` beside a review. Done
            2026-12-15 as `tools/review_patch.py` (the 12d json review entry below).
- [ ] From the 12g review-fixes self-review (2026-12-15):
      - [x] `check.py lint --changed` and `mutate.py --check-spec --changed`: the files and
            specs a branch changed, without naming them. Done 2026-12-15: both take an
            optional REV (main); the specs are those changed or holding an entry whose
            file changed (`tools/tests/test_check_select.py`,
            `tools/tests/test_mutate_since.py`);
      - [x] `check.py gate A,B,C` with one summary line per component. Done 2026-12-15:
            the per-component line names the steps that failed (`gate tcp: FAILED (tests
            linux-clang, release)`; `tools/tests/test_check_select.py`). Not run on a
            real gate in this batch;
      - code: a threaded test for the log ring's negative-gap clamp (an expected survivor
        today); `ntp::pool`'s `replaced()` ring becomes a view of its hold table when
        web-host's `ntp_service` is next changed.
- [ ] From the 12g (e) IPv6 and mDNS self-review (2026-12-15):
      - [x] `mutate.py --list` and `--estimate` (entries and oracle build/boot cost per
            spec), and each spec's summary printed as it finishes, so a timeout keeps
            results. Done 2026-12-15: kinds cmd, host and image; the cost uses ctest's
            last time per test and guessed build and boot times
            (`tools/mutate/estimate.py`, `tools/tests/test_mutate_estimate.py`); several
            specs run one after another with a summary line each, a spec whose baseline
            fails is refused and the others run (`tools/tests/test_mutate_cli.py`);
      - [x] `mutate.py --since` does not reselect a spec when its oracle changed only in
            comments. Done 2026-12-15: an oracle input (not the mutated file) whose C,
            C++ or Python change is only to comments and blank lines does not count
            (`tools/mutate/since.py`'s `code_changed`; `tools/tests/test_mutate_since.py`).
            A C++ raw string holding `//` is read as a comment from there;
      - [x] `footprint.py diff --base` prints section sizes (`.text` delta) as well as
            symbols. Done 2026-12-15: every `diff --symbols` prints a `sections:` line,
            `.text`, `.rodata`, `.data` and `.bss` with their subsections, before, after
            and the delta (`tools/tests/test_footprint.py`);
      - [x] `check.py test --like WORD`: every test `check.py list WORD` names. Done
            2026-12-15 (`tools/tests/test_check_select.py`);
      - code: an address-change hook in the IPv6 stack, so `native_ipv6` stops polling
        every second; one resolver path per image; the QEMU test's line checks
        order-independent where order is not the claim.
- [x] `tools/tests/test_perf_lock.py`'s "watch prints lines until the lock is free"
      failed once in `ci.sh deps` under a load of 11 (2026-12-15): `status --watch` exited 0
      with its last line still "lock: bench (pid ...)". Find whether `watch` can exit 0
      without printing the free line (a race between the holder's exit and the last read),
      or whether the test's 0.6 s hold is too short for that load; fix the tool or the test,
      and prove it with a loaded run. Failed again at load 8 (2026-12-16). The race it
      was: `watch` printed one reading of the lock and decided on a second, so a holder
      that let go between them left "held" as the last line of a 0 exit. It now reads once
      per round ("watch decides on the state it printed", failing on the old code with no
      timing involved). The test reads its own lock file (`lock.LOCK` is patched), not
      the machine's.
- [ ] From the 12g https shared-pool and NTP loose-ends self-reviews (2026-12-16):
      - `check.py gate` builds the targets its tests name in `build-target:` labels (the
        https gate never built `tls_interop_peer`, so `https_tlsfuzzer_*` failed on a
        fresh linux-clang and linux-asan tree);
      - the gate's summary lists failed tests apart from the slowest, and ends with a
        build-time and test-time line per preset;
      - `readme_image.py measure --build --write` rewrites the numbers and checks them
        in one command;
      - one shared `Footprint gate:` line parser in `check_release.py`;
      - `--dns6-late` waits, with a bound, for dnsmasq's first RA instead of a fixed
        restart point;
      - `h2_interop_test.py` gains a load case of several HTTP/2 connections with one
        uploading, to kill `examples/https`'s surviving spare-buffer mutant.
- [ ] From the 12g LOG-3 self-review (2026-12-16): `footprint.py diff --all-presets`
      (or a list of presets) diffs one target on every image preset at once, so an
      AArch64 cost is not skipped.
- [ ] From the 12g /now JSON self-review (2026-12-16):
      - `mutate.py --since` warns when most of its selection comes from changed oracles
        rather than changed entries (186 selected, 4 the branch's);
      - `footprint.py diff` caches the base build per commit (each diff rebuilt main's
        base, about 40 min over two rounds of cuts) and adds `--group` subtotals by
        feature.
- [ ] From the 12g Linux mDNS self-review (2026-12-16):
      - `mutate.py` rebuilds the restored target at the end of a run (or warns): the last
        mutant's binary stayed built and confused hand runs of netns tests;
      - `check.py list` gains a test listing for examples and platforms (`--exact` names
        no tests for hello-web, and web-host has no component gate; its work is gated by
        `gate hello-web`).
- [ ] From the 12g IPv6 coverage self-review (2026-12-16):
      - `footprint.py diff --base B` diffs against B's tip, so a branch behind main shows
        main's own changes as its cost: diff against the merge base, or warn when B is
        not an ancestor;
      - check a README's Verification section against its 15-line limit when it is
        edited (a lint step), not first at the gate;
      - `hello_qemu_test.py`'s scenario modes (`--mdns`, `--ipv6`, `--dns6-only`, ...)
        split into scenario functions or scripts.
- [ ] From the link-local loose-ends self-review (2026-12-16):
      - `check.py pycheck FILE`: import a lab test script and compile its regexes without
        booting QEMU (a first QEMU run died in 0.3 s on a Python error);
      - the hello-web QEMU tests' shared console helpers move into the lab module now
        that a third test (`link_local_qemu_test.py`) uses them.
- [ ] From the JSON loose-ends self-review (2026-12-16): `footprint.py diff` removes
      its temporary base worktree when stopped (a PAUSE left `/tmp/footprint-base-*`
      registered as a worktree).
- [ ] From the RTC time-quality self-review (2026-12-16):
      - `footprint.py diff --changed`: diff only the images whose sources include a header
        the branch changed;
      - `hello_web_qemu` creates `VTR_SAVE_SCREEN_DIR` when it is missing;
      - a symbol-budget gate on `hello_web_events` (the event log with no RTC), so a stamp
        or mark that leaks into it fails a ctest rather than a hand-run diff.
- [ ] From the hosted frame-names self-review (2026-12-16):
      - a tools/web/probe_page.py that serves a hosted binary, requests a failing route
        and prints its error page's trace (the probe was rebuilt by hand several times);
      - `trace_names.py --dump`: decode a table (an image's section or an appended one)
        into its rows, with each row's class.
- [ ] From the frame-classes self-review (2026-12-16): a resolver for a merge conflict
      in `readme_image.py`'s generated blocks (take either side, then `measure --build`),
      as `plan.py resolve` does for `PLAN.md`.
- [ ] From the IGMPv3 and link-local self-review (2026-12-16):
      - `check.py test`: keep a quoted filter with a space whole, and match `*` as a
        glob rather than literally;
      - `check.py gates A,B,C`: several gates in one run, one summary line each.
- [ ] From the mDNS address-line self-review (2026-12-16):
      - `footprint.py diff --base main`: warn when main has moved past the branch's
        merge base (the diff then counts main's own changes as the branch's);
      - a script that prints a log template's width on the console, with the prefix and
        its fields at their widest;
      - the harness prints both sides of a `CHECK_EQ` on a vector of strings;
      - `mutate.py` clears a lock whose PID is dead rather than refusing (a stopped run
        left one behind).
- [ ] From the showcase self-review (2026-12-16):
      - `mutate.py --presets A,B`: run selected entries on two presets in one run;
      - rename `tools/readme_image.py` to a name for what it now checks (the showcase and
        the README's teaser), in an upkeep pass;
      - the web serve loop that `web_serve_test` and `hello_web_memory` both carry, in a
        testing header of `web` (they are mirrored today).
- [ ] From the hello-web directions self-review (2026-12-15):
      - `mutate.py --since`: print the estimated time and the entry count first, and
        refuse past a limit without `--yes` (the hello-web spec's `--since main` selected
        136 entries, about 2.8 h, because hello.cpp is in every oracle);
      - `check.py gate --changed`: run only the steps a branch's changed files reach.
- [ ] From the web router gaps self-review (2026-12-15):
  - [x] An instruction-count tool: `tools/perf/insn.py` (callgrind instructions per
        operation of a bench binary less a zero-iteration run, `--by-function`, `--base`)
        over the harness's new `--iterations N` (`bench.hpp`).
  - [ ] `footprint.py diff --base main` over several targets in one run.
- [ ] From the uring IPv6 self-review (2026-12-15):
      - a parameter-renaming helper for `short-name` fixes (29 one-letter parameters
        copied from `net.hpp` were renamed by hand);
      - code: per-kind slot payloads in `uring`'s ring, removing the address union's 8
        bytes per slot (11b's "slot payloads per operation kind", measured first), and a
        comment in `raising` that a derived policy's `finish` is found by name lookup.
- [ ] From the prepared heads self-review (2026-12-15):
      - `tools/bench/collect.py --filter TEXT`, passed to each benchmark;
      - `footprint.py diff --top N`;
      - `check.py gate` prints a line as each step starts;
      - tests: one pinning HTTP/1.1's Content-Type-before-Server order, and a check that a
        wrapping handler forwards `prepared_heads`.
- [ ] From the web-json review fixes self-review (2026-12-15):
      - `mutate.py`: an entry whose oracle is a compile-fail test skips the generic
        compile pass;
      - `mutate.py --move-from SPEC`: move a review's entries into the components' specs;
      - `footprint.py diff`: say whether each side was rebuilt.
- [ ] From the build-target labels self-review (2026-12-15):
      - a `vtr_footprint_check` CMake helper that labels its test, emptying most of
        `tools/check-deps/unlabelled-tests.json`;
      - the label check moved into `tools/check-deps/`;
      - `rewrap.py` refills a tool docstring's indented usage paragraphs.
- [ ] From the request bodies stream self-review (2026-12-15):
      - [x] `build-target:` labels on the interop tests (`http2_interop`,
            `http2_stream_interop`, ...), and a check that flags a ctest test without one
            (naming one in `check.py test` built the whole tree: 250 s and 659 s). Done
            2026-12-15: the interop, compile-only and other script tests of http, http2,
            tls, https, quic, uring, crypto, regs, log, aarch64-kernel and the web app's
            credentials checks labelled (`build-nothing`, a new label, for a test needing
            no build); `tools/tests/build_target_labels.py linux-gcc --check` in `ci.sh
            deps` fails on any other test for which `check.py test` builds the whole tree
            (`tools/tests/test_build_target_labels.py`,
            `tools/tests/build_target_labels_mutations.json`, 10 killed);
            - [ ] label the tests the ratchet holds (`tools/lint/backlog.py
                  unlabelled-tests`: footprint gates, the web app's Linux and interop
                  scripts, ntp's interop, tcp's differential) and empty
                  `tools/check-deps/unlabelled-tests.json`;
      - [ ] `bench/collect.py --ab --base REV`: build the base revision in a scratch
            worktree;
      - [x] `check.py gate A,B`: several components, lint and deps run once. Done before
            this item was filed (commit 413030ef, `GateSeveral` in
            `tools/tests/test_check_targets.py`).
- [x] From the readme_image .vtrn row self-review (2026-12-15): the size block's last
      row ("Headers and alignment") takes whatever the others leave, unchecked; bound it
      (a few KB) so a new linker section fails `measure --check` instead of hiding there,
      and a `readme_image.py layout` mode printing how the PE and ELF sections line up.
      Done 2026-12-15: `HEADERS_BOUND` (6,000 bytes; the row is 2.6 KB) fails `measure`
      and `measure --check` outside 0 to the bound, writing nothing; `layout` lists each PE
      section with the ELF sections in it, `(no row)` on those uncounted
      (`tools/tests/test_readme_image.py`, 17 new entries of
      `tools/tests/readme_image_mutations.json`).
- [ ] From the 12g names and async frames self-review (2026-12-15):
      - `footprint.py diff-main TARGET`: the symbol diff against the merge base with
        main, built there in a scratch worktree;
      - `check_release.py --only CHECK`, runnable before a gate, so the release step's
        name and count checks fail early;
      - [x] `readme_image.py` reports the appended `.vtrn` name table as its own row (about
            48 KB of the size block is unexplained today). Done 2026-12-15: rows read from
            the .efi's section table (`.vtrn`, `.reloc`) and the ELF's (unwind tables,
            `.rela.dyn`), a last row of headers and alignment, and a total, so the rows add
            up to the file (`tools/tests/test_readme_image.py`, 17 entries of
            `tools/tests/readme_image_mutations.json`);
      - the image carries the ELF's `.rela.dyn` (18.5 KB of hello_web.efi's `.rdata`)
        beside the PE `.reloc` that `elf2efi.py` builds from it: drop it from the loaded
        segment if nothing reads it at run time;
      - the clone-suffix stripping moves into `tools/image-builder/trace_names.py`.
- [ ] From the --only branch self-review (2026-12-15):
      - one shared merge-base helper (tools/gitbase.py) for `mutate.py`, `rewrap.py` and
        `ci.sh`, which each compute it today;
      - `mutate.py --show-output`: print a surviving mutant's test output.
- [x] From the rewrap selftest self-review (2026-12-15):
      - [x] `mutate.py --only branch`: the entries added since the branch left main (and
            a hint in the "0 of N entries selected" line when `--only new` selects
            nothing after a commit). Done 2026-12-15 (`test_mutate_since.py`,
            `test_mutate_spec.py`; 14 entries of `tools/tests/mutate_mutations.json`);
      - [x] `rewrap.py --selftest-tree --changed`: only the files changed since main, fast
            enough for `ci.sh deps`. Done 2026-12-15: the last 25 merged branches' files
            took 0.01 to 4.7 s at a load of 12 to 14, so `ci.sh deps` runs it when the
            checkout has a main (`test_rewrap.py`, `SelftestChanged`);
      - [x] `check.py lint --fix` refills overlong comments with rewrap before
            clang-format, which breaks them unevenly. Done 2026-12-15 for `//` comments
            of the C++ files it formats (`test_check_lint.py`); `lint --fix` rewrites no
            `.py` file, so Python comments are left to `rewrap.py --fix`.
- [x] From the rewrap self-review (2026-12-15):
      - [x] `tools/lint/rewrap.py --selftest-tree`: the in-memory sweep of every tracked
            file (idempotent, every word kept, Python still parses), rerun after any
            change to it. Done 2026-12-15: 2,846 files in 21 s to 55 s by load (the C++
            comment scanner now jumps between the characters that can open a comment or
            literal); a manual step, too slow for `ci.sh deps`
            (`tools/tests/test_rewrap.py`, `SelftestTree`);
      - [x] `tools/check.py lint` prints the rewrap command beside an overlong comment
            line it reports. Done 2026-12-15: `py_lint.py` on a long docstring or `#`
            comment line, and the format step's failure on a long `//` comment line
            (`test_py_lint.py`, `test_check_lint.py`). No check reports long Markdown
            lines, so none names it there.
- [ ] From the mutate tool items self-review (2026-12-15):
      - [x] a rewrap tool (`tools/lint/rewrap.py`): rewrap a docstring or comment
            paragraph to the line limit (touching a file with overlong lines cost about
            ten edit-and-lint rounds). Done 2026-12-15: `rewrap.py FILE LINE`, `--check`,
            `--fix`, for Python docstrings and `#` blocks, `//` blocks and Markdown
            (`tools/tests/test_rewrap.py`, `tools/tests/rewrap_mutations.json`);
      - [x] close the unclosed `open()` calls in `tools/mutate/compile.py` and
            `oracle.py`. Done 2026-12-15, with the lock file `cli.main` left open when
            called in process (`tools/tests/test_mutate_cli.py`);
      - [ ] measure the scaled mutant limit's constants (5 times the baseline, 20 s floor)
            under two build-heavy agents' load.
- [x] From the web-json review self-review (2026-12-15): `mutate.py` runs a
      `needs_patch` entry on the working tree when the review's patch file does not exist
      yet (it is being written), instead of reporting it `[STALE]`. Done 2026-12-15: the
      entry is checked against the working tree's cases, and a stale filter's line says
      the patch is not written yet; `--with-patch` naming a missing file is still a
      problem (`tools/tests/test_mutate_spec.py`).
- [ ] From the 12g screenshots self-review (2026-12-15):
      - [x] `mutate.py`: a per-entry timeout scaled from the oracle's baseline time. Done
            2026-12-15: a `.py` or `.sh` mutant whose `cmd` builds nothing runs at most 5
            times its oracle's baseline time, at least 20 s and at most the 300 s default;
            an entry's `timeout` or `--timeout` is used as given
            (`tools/tests/test_mutate_oracle.py`, `tools/tests/test_mutate_cli.py`);
      - [ ] the hello-web QEMU lab (netns, dnsmasq, chronyd) as a module both
            `examples/hello-web/tests/hello_qemu_test.py` and `tools/screenshots/` import;
      - [ ] `tools/screenshots/screenshots.py --keep DIR`: keep a run's logs and
            screendumps.
- [ ] From the charconv CCV fixes self-review (2026-12-15):
      - [x] `mutate.py --test NAME`: the entries whose oracle is that test. Done
            2026-12-15: a `test` list's name, a test a `cmd`'s `tools/check.py test`
            runs, or a `cmd` word (globs match); with no `--spec`, every tracked spec
            (`tools/tests/test_mutate_since.py`, `tools/tests/test_mutate_cli.py`);
      - [ ] a host test of `tests/freestanding/charconv_cases.py`'s layout against
            `std::to_chars` (the generator lost "-0"'s sign; only QEMU caught it);
      - [ ] the no-OS console's formatting has no `%.*s`: name what it supports in
            tests/freestanding/README.md (new) or support it.
- [ ] From the charconv callers self-review (2026-12-15):
      - `mutate.py --since`: a header every oracle includes (charconv's `integer.hpp`)
        reselected about 4.5 hours of entries; narrow the selection to entries whose
        mutated file or test changed, the header only when the mutant is in it;
      - `mutate.py --batch`: several specs' entries run in one build per preset;
      - `footprint.py diff`: a cached base build per preset and target, reused until
        main moves.
- [ ] From the 12g (a) JSON self-review (2026-12-15):
      - `check.py lint --since REV`: every file the branch touched, not only the
        working tree's changes;
      - `tools/wait.py`: a log waiter that knows each tool's summary line (mutate,
        gate, test) and returns when it appears.
- [ ] From the charconv review self-review (2026-12-15):
      - [x] `mutate.py --check-spec` on a review spec: entries whose filter names a case
            only the review's patch adds (`--with-patch PATCH`, or a `needs_patch`
            marker). Done 2026-12-15: both; `"needs_patch": true` reads `X.patch` beside
            `X-mutations.json`, a string names a patch; the stale-filter line says how
            (`tools/tests/test_mutate_spec.py`, `tools/tests/test_mutate_since.py`); the
            charconv review's two CCV-1 entries carry the marker;
      - tools/size/stack_usage.py: per-function stack frames at a preset's flags, to
        back READMEs' stack claims;
      - [x] one shared exact-double reference module for tests and reviews (the second
            review to write one). Done 2026-12-15: `tools/reference/exact_double.py`
            (`tools/tests/test_exact_double.py`, 12 mutations killed), used by charconv's
            `exact_oracle.py` and `tests/freestanding/charconv_cases.py`.
- [ ] From the 12g h2 pool self-review (2026-12-15):
      - [x] `check.py test --plan`: how many build steps each named test adds (one name
            added 1,556 steps). Done 2026-12-15: per test and in all, from `ninja -n` on
            its targets; nothing built or run (`tools/tests/test_check_plan.py`). Not
            run on a real build tree in this batch (none configured in the worktree);
      - [x] `perf/lock.py status --watch N`: the load and builds while a lock wait runs.
            Done 2026-12-15: one line (time, holder, load, build count) every N seconds
            until the lock is free, 75 at `--timeout` (`tools/tests/test_perf_lock.py`);
      - code: an http2 benchmark case that takes long frames in pieces.
- [ ] From the charconv self-review (2026-12-15):
      - [x] `perf/lock.py status` reports a lock whose holder process is dead as free. Done
            2026-12-15: held only while a process holds the flock and the note's pid runs
            (a zombie does not); else `free (stale note: ...)`
            (`tools/tests/test_perf_lock.py`);
      - [x] `mutate.py --since REV` over several specs, one summary line per spec. Done
            2026-12-15: it already printed one per spec (the 12g (e) item's change); now
            tested with `--since` (`tools/tests/test_mutate_since.py`);
      - a `vtr_compile_fail` helper that takes DEPS, so `*_refused` include lists are
        not written by hand;
      - code: an out-of-line `std::uint64_t` `charconv::format_integer` for writers
        with many call sites (inlined at thirty calls it cost hello_web 5.7 KB).
- [x] From the 12g (f) self-review (2026-12-15):
      - [x] `mutate.py --since`: a mode that skips entries whose oracle only gained new
            source files (83 selected where 34 mattered), and a way to print only the
            selected indices. Done 2026-12-15: `--ignore-added` (a file added since REV's
            merge base, or untracked, reselects no old entry) and `--indices` (`SPEC:
            0-3,7`, as `--only` takes it; `tools/tests/test_mutate_since.py`,
            `tools/tests/test_mutate_cli.py`);
      - [x] `footprint.py probe`: shows which symbols a gate's patterns match in an image
            before the gate is written (two required patterns matched nothing). Done
            2026-12-15: `probe BINARY REGEX... [--top N]`, count, bytes, code bytes and
            the largest per pattern, exit 1 on one matching nothing
            (`tools/tests/test_footprint.py`);
      - [x] `plan.py resolve` (the lead): when PLAN.md is still unmerged but already holds
            no markers (a `plan.py write` ran first), stage it rather than report "no
            conflict". Done 2026-12-15: it regenerates the section and stages it, still
            refusing while a plan file is unmerged (`tools/tests/test_plan_resolve.py`).
- [ ] From the tools batch 4 self-review (2026-12-15):
      - [x] one shared helper for mutation-spec `entry_spans` and `rewrite_entry`, used
            by `tools/lint/move_entries.py` and `tools/mutate/rename.py` (today a copy).
            Done 2026-12-15: `tools/mutate/spec_text.py` (`rewrite_spec` with the fields
            each tool rewrites; a value found escaped stays escaped;
            `tools/tests/test_spec_text.py`);
      - [x] `mutate.py --only` takes ranges and `new` (entries not in HEAD's spec);
            `--list --at REV`. Done 2026-12-15: `--only 3-7,new` (`new` alone also over
            several specs); `--list`, `--indices` or `--estimate` with `--at REV` read
            the spec in REV's worktree (`tools/tests/test_mutate_since.py`);
      - [x] `check.py lint --changed` checks changed Python files too. Done 2026-12-15:
            `tools/lint/py_lint.py` (compiles, no unused import, added lines at most 100
            characters; `tools/tests/test_py_lint.py`, `tools/tests/test_check_plan.py`);
      - `readme_image.py`: code instantiated in the application's own object (about
        9 KB of templates in hello.cpp's object) placed by the symbol's namespace rather
        than left in Other.
- [x] From the json review fixes self-review (2026-12-15):
      - [x] `bench/collect.py` keys results by binary and benchmark, not benchmark alone
            (a saved base copy beside the new build merged into one table and the base
            was lost), with an A/B mode printing both columns and the ratio. Done
            2026-12-15: arguments are names or paths, runs alternate between binaries,
            `--ab A B` prints A, B and B/A (`tools/tests/test_bench_collect.py`);
      - [x] `perf/lock.py` or `wait.py`: one call that waits for a queued lock run to
            finish (today about 25 calls of 100 s). Done 2026-12-15: `lock.py wait PID
            [--every N] [--timeout S]`, a status line every N seconds until PID exits
            (`tools/tests/test_perf_lock.py`); the measure skill names it.
- [ ] From the 12g host review fixes self-review (2026-12-15):
      - [x] `mutate.py --check-spec` reports an entry whose `from` text now lives in another
            file of the component (a split left entries pointing at the old file). Done
            2026-12-15: a `from` found nowhere in its file is looked for in its component
            (the nearest directory with a CMakeLists.txt, else the file's own; build
            directories left out; 8 characters or more), and the `[STALE]` line ends `; it
            is in F (moved: point "file" there)` (`tools/tests/test_mutate_spec.py`);
      - [x] `footprint.py diff --symbols` hides zero-size renames by default. Done
            2026-12-15: a change of zero bytes is counted in a closing line, not listed,
            unless `--all`; `--same` still counts it (`tools/tests/test_footprint.py`);
      - [x] `plan.py resolve`: settles a PLAN.md "What's left" conflict (take either side,
            regenerate, stage). Done 2026-12-15: it refuses a conflict elsewhere in
            PLAN.md and an unmerged plan file (`tools/tests/test_plan_resolve.py`, on real
            merges in a fixture repository);
      - code: the Linux host warns once when `never_blocking` falls back to a blocking
        write.
- [x] From the tools batch 3 self-review (2026-12-15):
      - [x] `mutate.py --since`: a `cmd` entry that runs `tools/check.py test NAME` takes the
            named test's sources as its inputs, not every path-like word of the command (133
            QEMU entries were selected because `tools/check.py` changed). Done 2026-12-15:
            `NAME[,NAME] [-p PRESET]` are read as a test entry's would be; a test with no
            executable (a script, a QEMU runner) counts every file of the directory whose
            CMake files add it; the command's other words still count
            (`tools/tests/test_mutate_since.py`). Against HEAD~40, 11 such entries are
            selected instead of 133.
- [x] From the 12d json review self-review (2026-12-15):
      - [x] `tools/probe.py` accepts `--` before program arguments, as its docstring shows.
            Done 2026-12-15: everything after the first `--` is the program's
            (`tools/tests/test_probe.py`);
      - [x] a path-prefix rename for mutation specs, with an area-rename dry run. Done
            2026-12-15: `mutate.py --rename-prefix OLD NEW [--spec F] [--write]`, every
            entry's `file` and `cmd` path under OLD (`tools/tests/test_mutate_rename.py`);
      - [x] tools/review_patch.py: saves the test edits as the review's `.patch` and restores
            the files. Done 2026-12-15: `tools/review_patch.py REPORT.md PATH... [--keep]
            [--force]`, new files included, checked to apply in reverse before the restore
            (`tools/tests/test_review_patch.py`); the adversarial-review skill names it;
      - [x] `mutate.py` output numbers entries as the spec file does, or says they are
            0-based (one wrong entry was overwritten). Done 2026-12-15: 0-based kept (as
            `--only` takes them); a run, `--list` and a `[STALE]` report print one line
            saying so (`tools/tests/test_mutate_cli.py`).
- [x] The root README's hello-web section kept current (the owner, 2026-12-15). Done
      2026-12-15: `tools/readme_image.py sources` (in `ci.sh deps`) and `measure [--build]
      [--check]`, the map `tools/readme_image_parts.json` (tests
      `tools/tests/test_readme_image.py`, mutations
      `tools/tests/readme_image_mutations.json`):
      - [x] a check in `ci.sh deps` that the README's `cpp` block equals
            `examples/hello-web/hello.cpp` and its `cmake` block the `vtr_app` line of
            `examples/hello-web/CMakeLists.txt`;
      - [x] a script that measures the kvm-x86_64 image (file size, `.text`, `.rodata`,
            `.data`, buffers in `.bss`) and its code by part from the symbol table, with a
            checked-in map from namespaces to the parts, and rewrites the README's "What is
            in the image" between markers, dated;
      - [x] the map has no file-based rule: functions in anonymous namespaces (the UEFI
            stack switch, `dynamic_cast`'s walker, about 3 KB) and static initializers
            land in "Other"; placing them needs the object file each came from (a link
            map), which the symbol table does not give. Done 2026-12-15: `measure` reads
            `hello_web.map` (or `--map`) and places a name no regex takes by its object's
            library, `libvtr_NAME.a` as `vtr::NAME` (`tools/tests/test_readme_image.py`
            links an image with ld.lld-20). On the main checkout's kvm-x86_64 image,
            Other fell from 17.8 to 10.9 KB (Boot +4.4 KB, Exceptions +2.5 KB, HTTP
            +0.1 KB);
            - [ ] the README's block is not remeasured here (the 12g (f) worker holds
                  README.md): the next `readme_image.py measure` changes its numbers;
            - [ ] the 9.3 KB left in Other comes from `hello.cpp`'s own object (templates
                  instantiated there: std:: algorithms, formatting) and 1.6 KB from
                  web-host's `host.cpp`; an object of the application has no library to
                  name, so placing it needs a rule by symbol, not by file.
- [ ] From the 12d json self-review (2026-12-15):
      - a fuzz-run helper: a 10 s smoke run, then the long run, with executions and
        new-coverage counts printed;
      - `footprint.py report --component NAME`: a component's text by object and symbol;
      - code: an integer-only json footprint consumer with a symbol check that no decimal
        code links (the claim is unmeasured).
- [ ] From the tools batch 5 self-review (2026-12-15):
      - [ ] rerun the old `tools/tests/mutate_mutations.json` entries that `--since main`
            selected but batch 5 did not run (202 selected, about 35 minutes; only the
            46 added or rewritten ran, all killed): `tools/mutate.py --spec
            tools/tests/mutate_mutations.json --since 7dda18a1~1 --quiet` in the
            background, with a timeout over an hour and its output in a file, not a pipe;
      - [ ] the two unused imports `tools/lint/py_lint.py` will refuse when their files
            next change: `json` in `tools/coverage/coverage.py`, `os` in
            `tools/tests/test_check_gate.py`;
      - [ ] `mutate.py --estimate` for `cmd` oracles from their last measured time (it
            said ~6 min for a 30-entry run of 30 s oracles, and 35 min for 202);
      - [ ] a `mutate.py` run writes its verdict lines to a file as it goes (a run piped
            through `tail` and stopped at its timeout lost every result).
      - [ ] `check.py test NAME --presets no-os`: the five no-OS presets, one line each
            (13j T6 ran `throw_causes_qemu` preset by preset).
      - [ ] `footprint.py diff --images a,b --presets p,q`: one table for a brief's
            "both architectures" (13j T6 ran four diffs by hand).
      - [ ] `footprint.py bss IMAGE [--top N] [--match RE]`: the largest static objects
            (the 0113 record took every figure from `nm` by hand).
      - [ ] `rewrap.py --check FILE --lines A-B`: check only an edited range of a long
            plan file.
      - [ ] `mutate.py` selecting only entries whose mutated file changed (not their
            oracle's sources): the https/mDNS work's `--since main` selected 235 entries
            (about 5.3 h), about an hour by file; and per-entry progress lines under
            `--quiet`.
      - [x] `check.py test` keeps a failed run's log under its own name,
            `NAME.failed-YYYYMMDD-HHMMSS.log` beside it, the newest five per test
            (`keep_failed`, `tools/tests/test_check_keep_failed.py`), and its failure line
            names that copy.
            - [ ] It says when a named test is registered only on another preset instead
              of failing.
      - [ ] `mutate.py FILE ... TEST -p PRESET --append-to SPEC` writes the entry
            without its `"preset"`, so `--check-spec` then refuses it (a kvm-x86_64
            `hello_web_qemu` entry, 2026-12-16; the preset was added by hand).
      - [ ] `readme_image.py resolve`: settle a conflict in its generated blocks only (a
            whole-file `--theirs` on the showcase dropped a hand-written line).
      - [ ] A code-size proxy without an image build: compile one image source (as
            `hello.cpp`) against an overriding include directory and report its
            symbols, so a prototype's cost reads in seconds (12d's analysis).
      - [ ] `bench.hpp` per-item mode, so `insn.py` counts a single request of a
            benchmark's set.
      - [ ] `insn.py` builds a GCC `-O2` binary itself (linux-gcc is Debug: the routing
            work built GCC's by hand), and an instruction-count ratchet per benchmark,
            as the footprint gates ratchet bytes (WRP-3's inlining has no other guard).
      - [ ] `footprint.py diff --base` defaulting to the merge base (a diff against a
            main that had moved showed only main's drift), and `tools/footprint/linkers.py
            SYMBOL_REGEX`: the built binaries that link a symbol, so a brief names the
            binaries to measure (the dual connector is in `hello_web_events6`, not
            `hello_web`).
      - [ ] `footprint.py` one line per image summary mode; and the build tools refuse
            to start while the checkout's `mutate.py` lock is held (an image build ran
            beside a mutation run that was rewriting sources).
      - [ ] `footprint.py diff --symbols` names the padding a section grew by: the bytes
            between symbols before and after, and the aligned symbol whose gap changed
            most (12g (d)'s qemu-aarch64 `.text` +2,108 against symbols +864 was +1,312
            of padding before the 2 KB-aligned `vtr_a64_vectors`, found by hand with
            `llvm-nm -S`); and the head build it measures refuses to start while the
            checkout's `mutate.py` lock is held (the same work's first aarch64 diff was
            built beside a mutation run and reported `.rodata` +2,128 where a clean build
            gives +32).
      - [ ] `check.py test NAME --repeat N` on `keep_failed`: a failure rate, and every
            failed run kept (the hello_web_qemu flake hunt wrote its own loop); and
            `check.py test` accepting the test names after `-p`, or naming the mistake.
      - [ ] `hello_qemu_test.py --keep-console FILE`: keep a passing run's console to
            read (the mDNS conflict work had none to check the ready line against;
            asked for again by the ready-line rename work).
      - [ ] `tools/perf/insn.py` and `tools/lint/py_lint.py` executable (run directly,
            each fails "Permission denied"); `insn.py` names the valid iteration
            multiple when it refuses a count.
      - [ ] `footprint.py absent NAMESPACE -p PRESET IMAGE`: fail if any symbol of the
            namespace is in the image (.elf, .efi, .map), replacing a hand `nm` check
            (the `parse` worker ran it on three files).
      - [ ] `check.py list [--exact] async-io` lists only `async-io_footprint`: tests of a
            hyphenated component use underscores (`async_io_stream_test`) or the
            parser's name (`address_text_fuzz_replay`), and `exact_match`
            (`tools/check.py`) compares the name as written. Match tests by the
            component's directory (a ctest property) or at least `-` as `_`; then drop
            the interim line in `vtr-worker.md`.
      - [ ] `check.py test --component NAME -p A,B` with one summary, and
            `mutate.py --only branch` over every spec changed since main in one call
            (io-prototype step 2b).
      - [ ] `tools/perf/collect.py --filter CASE` (the http A/B pairs spent 6 of 8
            minutes on cases nobody asked for), and every missing binary named before
            it takes the lock (it stopped at the first).
      - [ ] `tools/bench/at_commit.py REV TARGET`: build a benchmark at a past commit
            with the current harness (the batch set up five worktrees by hand, the http
            regression four more); `insn.py --diff OTHER`, a per-function change
            between two binaries (`--base` prints only the new list), `--pair A B`
            printing two cases of one bench side by side under their names, and
            `--filter` matching a case's exact name (a substring summed two cases into
            a false 2x regression); and
            `insn.py` naming a harness without `--iterations` instead of printing
            valgrind's log.
      - [ ] `tools/probe.py --sizeof TYPE...`: `sizeof` of private nested types through a
            generated probe (gdb has no type information for `vtr::net` in the image);
            and `qemu_run.py --print-defaults`: each architecture's default memory and
            CPU count (the tables design took three greps to find `-m 256`).
      - [ ] `probe.py --sizes -p PRESET scratch.cpp`: compile with a target's flags and
            print each function's size, to compare forms of one change.
      - [ ] `tools/lint/rename_short.py FILE OLD NEW`: rename a one-letter name within
            its scope (the I/O prototype's step 1 renamed by hand across 11 files for
            `short-name`).
      - [ ] `mutate.py --check-spec` warns when an entry's `to` drops a parameter's or
            local's only use: the `(void)name;` rule in tests.md is broken in nearly every
            batch (six rebuilds in the flake fix, two INVALID in the https and NTP
            status work), so a check pays where a rule has not.
- [ ] From the 12g page-heap chunks self-review (2026-12-16):
      - [ ] `footprint.py diff --fold-renames`: pair symbols that differ only in a
            config-namespace suffix, so a config macro change does not fill the diff.
      - [ ] `qemu_run.py --silent-timeout S`: fail when the image prints nothing within
            S seconds of the firmware handing over.
      - [ ] `check.py affected-tests HEADER -p PRESET`: the tests a header change
            reaches.
- [ ] From the io-prototype step 4 self-review (2026-12-16):
      - [ ] `insn.py` warns when its filter selects more than one benchmark (a split case
            whose name held the whole case's name read as +116%); `insn.py --base REV`
            builds the base revision itself (with `at_commit.py` above).
      - [ ] `tools/mutate.py --move-entries SPEC_FROM SPEC_TO --match RE`: move entries
            between components' specs, refiltering their tests.
- [ ] From the one-arena design self-review (2026-12-16):
      - [ ] `insn.py --each --minus BASE --per N`: a probe's per-variant table without
            hand arithmetic.
      - [ ] `probe.py` puts `tools/bench/include` on its include path, and `probe.py
            --insn FILTER` builds and counts in one step (a failed compile let `insn.py`
            measure the previous binary).
- [ ] From the io-prototype step 4 second self-review (2026-12-16):
      - [ ] `insn.py --target NAME -p PRESET --filter A --filter B`: builds the target,
            finds its binary, refuses a filter matching two cases.
      - [ ] A tools/perf/variants.py: instructions per case for each compile-time
            variant of a benchmark, as one table.
      - [ ] `check_release.py` prints its usage when run without a build directory.
- [ ] From the 12g (i1) stack tables self-review (2026-12-16):
      - [ ] `footprint.py diff --against DIR`: diff against a saved baseline build.
      - [ ] `check.py test --dependents NAME -p PRESET`: the tests of every component
            that links NAME (with `affected-tests` above).
      - [ ] `size_check.py` reports each file's headroom against its entry, so a worker
            sees a header near its limit before the tests.
- [ ] From the buffer ring growth self-review (2026-12-18):
      - [ ] `insn.py --base-rev REV` builds the base binary itself.
      - [ ] `check.py` prints a built target's binary path.
- [ ] From the uring exchange self-review (2026-12-18):
      - [ ] `mutate.py` gives each entry a timeout, so a mutant that hangs is killed fast.
      - [ ] `check.py gate` goes on past a deps failure that is only a stale `PLAN.md`.
- [ ] From the dashboard screenshot self-review (2026-12-18):
      - [ ] A stand-in test of `screenshots.py`'s whole run, so a route change that
            breaks its traffic fails a test.
      - [ ] `screenshots.py --dashboard-only --hold S` boots the image and keeps it up
            for probing.
- [ ] From the 11b stream prototype self-review (2026-12-18):
      - [ ] `insn.py` refuses a filter matching several benchmarks, or gains an exact
            name option.
      - [ ] `mutate.py --only failed` reruns the last run's survivors and invalid entries.
      - [ ] `mutate.py --relocate` fixes entries whose quoted line moved in its file
            (11b step 2 self-review).
- [ ] From the small-items sweep self-review (2026-12-18):
      - [ ] `mutate.py --survivors [--grep]` lists the expected survivors citing a plan
            item.
      - [ ] `rewrap.py` keeps a new plan item's hanging indent.
- [ ] From the console cut self-review (2026-12-18):
      - [ ] `hello_qemu_test.py` streams its console to a file, so a ctest timeout
            leaves it (two aarch64 timeouts left nothing).
      - [ ] A script that searches session transcripts and saved logs for a console
            around a pattern.
      - [ ] `tools/perf/insn.py` is executable.
- [ ] From the live log self-review (2026-12-18):
      - [ ] `readme_image.py sources` names both differing lines.
- [ ] From the server-sent events self-review (2026-12-17):
      - [ ] `source_lint.py` reports an unparenthesized `requires` clause itself, not
            findings on untouched lines after it.
- [ ] From the 12g request counts self-review (2026-12-17):
      - [ ] `check.py gate` checks the generated indexes first (a stale decision index
            failed a three-minute gate).
- [ ] From the 12g DHCP and mDNS metrics self-review (2026-12-17):
      - [ ] `ci.sh deps` names the phase file that changed when `PLAN.md` is stale.
      - [ ] The twin's DHCP metrics case copies `dhcp::client_stats`'s member names in a
            local struct: a test that fails off the UEFI build when a name changes.
- [ ] From the 12g metrics self-review (2026-12-17):
      - [ ] `mutate.py --only new` skips entries already run in this tree (or takes
            `--last N`): one added entry reran 17, about 23 minutes.
      - [ ] `source_lint.py` reads a member function's trailing `requires` clause
            without losing the access section that follows.
- [ ] From the 12g dashboard self-review (2026-12-17):
      - [ ] A check that hello-web's README line count matches `hello.cpp`.
      - [ ] `tools/cmake_tests.py` reads `string(LENGTH)`, or `mutate.py` names what
            it cannot read.
- [ ] From the plan reorganization self-review (2026-12-17):
      - [ ] `plan.py move --batch FILE`: every move in one pass, no driver script.
      - [ ] `plan.py move --prune`: drop the "From" bullets and headings a move empties.
      - [ ] `plan.py check --milestones`: an open phase in no milestone row, in two, or
            only under a range row fails.
      - [ ] `rewrap.py` refuses a line inside a generated section.
- [ ] From the 12g cost recovery self-review (2026-12-17):
      - [ ] `check.py list --exact -p PRESET`: a test list naming only what the preset
            registers.
      - [ ] `footprint.py sizes ELF REGEX`: symbol sizes from a built image, no build.
      - [ ] A `mutate.py` mode running one mutant against every case of a test and
            naming the cases that kill it.
- [ ] From the 12g (i) table limits self-review (2026-12-17):
      - [ ] `mutate.py --append-to` writes `preset` when `-p` is given.
      - [ ] `check.py test --component-set` leaves out footprint tests and prints its
            step count before building.
      - [ ] `check.py test --from-log LOG -p PRESET` reruns another run's passed tests on
            a new preset.
- [ ] From the 12g (c) no-MMU region self-review (2026-12-17):
      - [ ] `check.py list NAME -p PRESET` prints a ready test list for a cross-preset
            component.
      - [ ] `rewrap.py` stops at a `// ---` divider line.
      - [ ] `check.py build` warns when a source changes while it builds (a baseline
            built under an edit is not a baseline).
- [ ] From the 12g (g) object and frame pools self-review (2026-12-17):
      - [ ] A `mutate.py` mode selecting only entries whose oracle lost an assertion or
            was removed (`--since` picked all 95 http and 30 web-app entries for a type
            rename in the tests).
      - [ ] `tools/perf/insn.py` is executable.
- [ ] From the `default_pool` give-back self-review (2026-12-17):
      - [ ] `insn.py` table mode over several benchmarks, and `--base-rev REV` that
            builds the baseline itself.
      - [ ] `check_release.py` collapses whitespace when matching a hazard title (a
            CHANGELOG wrapped at 90 characters splits it).
      - [ ] `rewrap.py` keeps a "Built (" line as its own paragraph inside a list item.
- [ ] From the arena review fixes' self-review (2026-12-17):
      - [ ] `check.py test --component NAME -p PRESET` skips the tests the preset does
            not register (linux-asan lacks `http_frames`) instead of aborting.
      - [ ] A `mutate.py` selector for the functions a branch changed (`--since main`
            picked about four hours of entries).
      - [ ] `mutate.py --check-spec` covers `plan/reviews/*-mutations.json` and reports
            an entry whose `from` line no longer exists as stale.
- [ ] From the 12g (h) self-review (2026-12-17):
      - [ ] `footprint.py diff` and `insn.py --base` default to the merge base, or warn
            when main is ahead of it.
      - [ ] `check.py test` reports a test killed for memory and each test's peak
            resident size.
- [ ] From the 12g (i4) self-review (2026-12-17):
      - [ ] `readme_image.py resolve`: settle a merge conflict in the image numbers by
            taking either side and measuring.
      - [ ] `check.py gate A,B` runs several components' gates with one tidy and one
            deps pass.
      - [ ] `mutate.py --check --compile` compiles every entry's mutant without its
            oracle, finding INVALID entries before the run (with the `--keep-going`
            request below).
- [ ] From the 12g small-pools self-review (2026-12-17):
      - [ ] `check.py test --component-set` warns before it plans the whole preset (it
            built 1,771 steps for netstack's set).
      - [ ] `mutate.py` stops before running oracles when mutants do not compile, unless
            `--keep-going`.
      - [ ] `check.py test --show-output PATTERN` prints a test's measurement lines
            (asked again by the (h) web-app twins and (c) self-reviews: per-case refusal
            counts, QEMU tests' matched lines).
- [ ] From the core/arena adversarial review's self-review (2026-12-17):
      - [ ] `probe.py --link` resolves a component's link dependencies (it failed on
            `default_pool`'s), or lists the ones missing.
      - [ ] A `--rebase` mode for review repro patches: reapply onto main, regenerate.
      - [ ] `check.py test`'s help says how its case filter is matched, and a filter
            that matches no case is an error.
- [ ] From the 0114 steps 5–6 self-review (2026-12-17):
      - [ ] `mutate.py --spec SPEC --only changed`: the entries in files the branch
            changed.
      - [ ] `check.py list --tests REGEX`: ctest names matching a pattern.
      - [ ] A removed-names sweep: given names, every file outside history that still
            names them, run before the first gate.
      - [ ] `ci.sh deps`'s ratchet failure says when main has already pruned the
            entries (merge main).
- [ ] From the 12g (f) paged pools self-review (2026-12-17):
      - [ ] `check.py test` warns when a named test plans the whole tree (the m1_linux
            tests did, held in `unlabelled-tests.json`'s ratchet; labelled and pruned).
- [ ] From the 0114 step 3 self-review (2026-12-17):
      - [ ] `tools/repeat.py N -- CMD`: rerun a flaky test, recording each run's load,
            time and result.
      - [ ] `mutate.py --grep-from OLD`: every spec entry whose `from` quotes OLD (with
            `mutate.py stale` below).
      - [ ] `plan.py add-sub "PARENT LINE" TEXT`: add a sibling sub-item at the right
            depth.
- [ ] From the 12g (e) TCP leases self-review (2026-12-17):
      - [ ] `readme_image.py measure --diff`: separate drift already on main from the
            branch's change.
      - [ ] `footprint.py diff --symbols --match REGEX`.
- [ ] From the 0114 step 2 self-review (2026-12-17):
      - [ ] `readme_image.py resolve`: settle a merge conflict in the generated image
            numbers by remeasuring and staging.
      - [ ] `mutate.py stale SPEC`: list entries whose `from` text no longer occurs.
- [ ] From the 12g (d) paged pool self-review (2026-12-16):
      - [ ] `probe.py -p PRESET`: compile the experiment with a cross preset's toolchain.
      - [ ] `footprint.py diff` over several targets in one call, with the `--summary`
            table below.
- [ ] From the 12g (i3) lists and bitmaps self-review (2026-12-16):
      - [ ] `insn.py --by-function --base OTHER`: a per-function diff against the base.
      - [ ] `check.py includers HEADER`: how many targets and build steps a header
            change rebuilds, per preset.
      - [ ] `footprint.py diff --summary`: the section deltas and the ten largest symbol
            changes only.
      - [ ] Globs in `check.py test` names (`m1_sim*`).
- [ ] From the 12g host HTTPS handshake self-review (2026-12-21):
      - [x] `tools/kernel_vm.py (--kernel VMLINUZ | --ci-kernel) [--cpus N] -- CMD` boots
            an installed kernel under QEMU/KVM (about a second) with the host root
            read-only over 9p under a tmpfs overlay and runs CMD as the calling user
            (`setpriv`; `--root` stays root): `tools/kernel_vm/init.c`, compiled static
            into a cache directory that keeps only the current build; the 9p and overlay
            modules and their dependencies from `/lib/modules/<release>`'s `modules.dep`,
            loaded compressed when the kernel decompresses modules itself
            (`CONFIG_MODULE_DECOMPRESS`), else `.gz` and `.xz` decompressed first and
            `.zst` refused; CMD's exit status passed back through a second serial port
            (124 on `--timeout`, 125 when none came). Tests:
            `tools/tests/test_kernel_vm.py` (the initramfs unpacked again, no QEMU);
            mutations: `tools/tests/kernel_vm_mutations.json`.
      - [ ] From the L2 self-review: `footprint.py diff --base` caches its base build
            per revision and preset (six runs rebuilt one base); `mutate.py
            --append-to` takes several mutations sharing one baseline (nine baselines
            ran for one spec). The L4 self-review asked for the same base reuse
            (`--keep-base DIR`), and the dashboard self-review for several images in
            one base build.
      - [ ] From the dashboard self-review (2026-12-22): `mutate.py --touching FILE`
            lists the entries of every spec that quote FILE, before it is rewritten;
            `rewrap.py --lines A-B` refills only those lines (a whole-item rewrap made
            a one-line edit a 160-line reflow).
      - [ ] From the L4 self-review (2026-12-22): `tools/footprint/callees.py SYMBOL`
            lists the callees of a symbol that differ between base and branch (the
            Clang inlining shift showed only by comparing `value<T>`'s sizes by hand);
            `check.py list --tests` prints a list ready for `check.py test`;
            `docs_check.py` compares a tick's "(N cases)" with the test file's
            `TEST_CASE` count.
      - [ ] `tools/repeat.py TEST -n N [--load K]`: a test's failure count over N runs
            under K busy loops, before/after binaries side by side (or `check.py test
            --repeat N`: a one-line pass count and min/median/max time; the /now worker
            ran shell loops).
      - [ ] `rewrap.py` says "already wrapped" for a list item with a 93-character line
            holding inline code; it states the width it checked.
      - [ ] `check.py build --at REV --out DIR`: build a revision's binaries without
            touching the worktree (the "before" side of a repeat count).
- [ ] From the 12g T1 race-child self-review (2026-12-21):
      - [ ] `footprint.py` and `readme_image.py` count symbols that share an address and
            size once (an alias added +91 bytes on paper, 0 of `.text`).
      - [ ] `mutate.py --match` searches an entry's `to` text, or its help says which
            fields it searches.
      - [ ] `footprint.py snapshot NAME` / `compare NAME`: keep a build's sizes and diff
            a later one against them (the worker wrote its own scripts).
- [ ] From the 12g T1 boundary-chain self-review (2026-12-21):
      - [ ] `footprint.py diff --base REV --head REV TARGET`: build both revisions in
            scratch worktrees and diff them (a feature's cost from before its first
            commit, without later commits swamping it).
      - [ ] `footprint.py diff --disasm SYMBOL`: one symbol's instructions in both
            builds, addresses masked.
      - [ ] Both with `--patch FILE` on the head revision (the T1 pay-for-use worker
            applied and reverted one by hand three times), and `--base-patch FILE` on
            the base (a synthetic "feature removed" baseline: the when_all worker).
      - [ ] `footprint.py links SYMBOL IMAGE...`: which images link the code, before
            building any to diff (two +0 builds of images that never linked it).
      - [ ] `frames.py list` prints the full demangled name its spec `pattern` matches,
            or the pattern matches what `list` prints.
- [ ] From the 12g sim-week time self-review (2026-12-21):
      - [ ] `mutate.py --append-to` records the run's `-p` preset in the entry, and takes
            several mutations in one call, building and running each once (the
            --dns-timeout-ms worker built each mutant twice).
      - [ ] `check.py test --time NAME -p A,B,C`: one test's ctest time on several
            presets, the load beside each.
      - [ ] `tools/ci/run.py` excludes the `long` label on linux-gcc and linux-asan;
            with `m1_sim_week` under a minute on all three, decide whether it still
            should.
- [ ] From the 11b unfinished-status self-review (2026-12-21):
      - [ ] `size_check.py --report`: each file's and function's size against its limit
            (it prints only `[ok]` today).
      - [ ] `readme_image.py --check` tells the branch's own drift (to rewrite with
            `measure`) from drift already on main.
- [ ] From the 11b held-response self-review (2026-12-21):
      - [ ] `check.py list --footprint NAME`: the footprint tests that measure a
            component, generated ones (`vtr_library(FOOTPRINT ...)`) included, and
            whether each has a byte budget or only require/forbid lists.
      - [ ] `frames.py list` applies a budget's `exclude`, so test handlers do not look
            like server growth.
- [ ] From the 11b app buffer waits self-review (2026-12-21):
      - [ ] `footprint.py same`: many images against one base in one call, keeping the
            base binaries for disassembly; a `--bytes` mode that compares the files
            byte for byte (`--same` compares sections and symbols only).
      - [ ] `check.py test` refuses a list that would build the whole tree unless a flag
            says so (an unlabelled composition test pulled in 546 s).
      - [ ] `check.py test --component NAME -p A,B`: a component's tests on each preset,
            dropping those a preset does not register (a `check.py list --exact` list
            fails at once on linux-asan, which has no `http_frames*`).
- [ ] From the upkeep-after-HTTP self-review (2026-12-21):
      - [ ] `split_header.py` moves named types to another public header (it moves bodies
            to `detail/` only), with the export include and the entries that follow.
      - [ ] `move_entries.py` and `split_header.py` are run by path in their usage and in
            `headers.md`, but are not executable.
- [ ] From the 12g (i2) connection chunks self-review (2026-12-16):
      - [ ] `mutate.py --rerun-failed LOG`: rerun the entries a log marked SURVIVED or
            INVALID.
      - [ ] `check.py test` warns before a build of more than about 300 steps, naming
            what pulled the tree in (the 12g (e) review: refuse above about 600 without
            `--full`; `check.py list` marks image-building tests); `check.py standalone
            NAME` outside the gate.
- [ ] From the 12g arena self-review (2026-12-16):
      - [ ] An inline_count.py in tools/perf: the instructions in one function's body
            as compiled, for fast-path claims (with `linkers.py` above for choosing the
            image).
