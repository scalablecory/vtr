# Tools

Tool requests: what the self-reviews and reviews found missing or misleading in
`tools/`, one item per request with the session that filed it. Like
[upkeep.md](upkeep.md), this file belongs to no phase and gates no milestone; an item
is done in a commit of its own when a light slot is idle. The items moved here from
phase 13h on 2026-12-14 with the owner's approval
([the reorganization](reviews/2026-12-14-plan-reorganization.md), change 2), word
for word; the ones nested under Q1 there are top level here (shifted left by two
spaces). Ticked items stay as the record.

Triaged on 2026-12-23 (no script or build ran for it): the requests are grouped by tool in
the buckets below, each with an id (A1, B2, ...) for the priority list. Requests that ask
for the same thing are one item, with every source named, "(from the X self-review, DATE;
also Y, DATE)", and the strongest evidence any gave. A request found already done is
ticked with its commit; one overtaken is ticked "obsolete: <why>". The ticked items of
each bucket are under its "Done" list, shortened to what landed; the full text of every
request before the triage is `git show bb844ffd4:plan/tools.md`. An item marked "Held"
waits on files a Linux worker is changing. Bucket O holds what was filed here but is not
tool work (rules, skills, briefs and code), for the lead. New requests go under the bucket
they fit, with the next free id; no new headings. The Windows PC's sessions number theirs
from 60 up in every bucket (E60, J60), every other session below 60.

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
- [ ] **A72.** From the self-review of tools batch 14 (2026-12-25): `mutate.py --compare
  OLD.jsonl NEW.jsonl` prints the counts of two verdict files and each entry that differs
  (was a survivor one before?); a run says at its start when most mutants cannot be
  compiled ahead because the tree was never built (190 of 256 in one run, seen only at its
  end); `--append-to` takes the spec from a field of the proposed entry.
- [ ] **A73.** `mutate.py` runs its oracles in parallel, each in a view of the tree and a
  build directory of its own. They are nearly all of a run's time since A71 (7 min 21 s for
  256 entries with every object cached). The verdict would then rest on the isolation:
  compare the verdicts of whole specs, and only if mutation time still matters. (The same
  self-review.)
- [ ] **N79.** `gheap`'s mutation entry 157 survives, with the old `mutate.py` too:
  without `all.abandoned.lock()` in `before_fork`, `gheap_system_test` passes. Its thread
  with no heap calls `collect()`, which asks for the store's lock first and so waits
  either way. The case needs a call that takes the lock of the list of heaps alone. (Tools
  batch 14, 2026-12-25.)
- [ ] **A43.** After a CMakeLists edit, `mutate.py --since main` puts nearly every entry in
  build scope (482 of hello-web's, 100 minutes to 8.8 hours): limit the scope to the CMake
  targets whose lines changed. (From the 12g dashboard self-review, 2026-12-24.)

- [ ] **A42.** `mutate.py --since` selects every entry whose oracle includes a changed
  header, even when the change only adds a member nothing in that oracle calls: 96 of
  quic's 102 entries (1133 s) ran for a new harness method and a moved helper. Skip an
  entry whose oracle cannot reach the changed lines. (From the QUIC and HTTP/3 batch's
  self-review, 2026-12-24.)

- [ ] **A0b.** `mutate.py --why-killed`: which check (file, line, message) killed each
  mutant, instead of digging it out of `build/logs/`. (From the M5 HTTP-versions
  self-review, 2026-12-23.)
- [ ] **A8.** `--check-spec` warns about an entry whose `why` names a sanitizer but which
  pins no preset. (From the web::h3 batch self-review, 2026-12-22: an ASan-only kill ran
  on linux-gcc and survived.)
- [ ] **A10.** `--repeat N` for entries whose oracle boots an image or depends on time,
  and `--tally`. (From the Windows PC's NetVSC, VMBus, heap and shim self-reviews,
  2026-12-22.)
- [ ] **A11.** A mutant stopped by a `static_assert` counts as killed. (From the RP1 SPI
  and I²C self-review, 2026-12-13.)
- [ ] **A15.** A ledger of mutation coverage: compare required per-spec selections with
  retained entry results and report missing coverage before closeout. Record
  selection/composition scope, expected survivors, compile-pass, compile-unchecked and
  invalid inputs separately from oracle verdicts; label historical and superseded
  evidence, so branch-only results do not pass for the full affected selection. Retain
  per entry: source and replacement hashes, effective preset and oracle, compile status
  and reason (an absent compile database included), baseline, verdict, elapsed and the
  aggregate exit; repository-relative spec paths; unique entries, repeated proofs and
  retained results apart; every member of a combined oracle, restoration evidence and a
  retained proof's origin; an explicit nondefault preset kept when a killed entry is
  appended. Produce it during the run. Invalid compiles are not kills, and an unchecked
  prepass is not C++ compile proof. (From the M5 trace-lifetime self-review, 2026-12-19;
  also TCP metadata and native HTTP continuation, 2026-12-19; counted-parts, adjacent
  receive and native TCP close, 2026-12-20; parser experiments, TAP/holes and adapter
  lifecycle, 2026-12-20; selected source-wait, 2026-12-21. Evidence: counted-parts joined
  72 current and 97 retained into 169 unique; adjacent 14 retained plus two reproofs into
  16, 15 plus six into 21, 18 reader proofs bounded; basenames alone confused web 272–273
  with netstack entries; parser experiments' 25 final entries plus two label entries
  included reproofs and no total elapsed was emitted; native TCP close joined 189
  final-source entries and three retained proofs into 192 dispositions across 33 logs;
  TAP/holes' 337 dispositions joined 263 retained proofs, five current, 68 reproofs and
  one held, with 65 compiled mutants and three unchecked CMake-command prepasses;
  adapter lifecycle's 29 current entries joined 74 historical ones of unknown preset;
  source-wait's 107 retained proofs stayed historical beside 19 current, 18 GCC and one
  ASan.)
- [ ] **A16.** `--touching FILE` (or `--grep-from OLD`): the entries of every spec that
  quote FILE or the text OLD, listed before the file is rewritten. Today
  `--check-spec --changed` finds them only after. (From the 13h split-tooling
  self-review, 2026-12-14: a `split_header` spec quoted `move_entries.py` and only
  `ci.sh deps` found it stale; also 0114 step 3, 2026-12-17; the host HTTPS handshake's
  dashboard self-review, 2026-12-22.)
- [ ] **A17.** `--check-spec` takes the `A,B,C` list form `--spec` takes (today each
  `--check-spec` names one). (From the 12d throw-capture self-review, 2026-12-14.)
- [ ] **A19.** Move entries between specs: `--move-from SPEC` (a review's entries into
  the components' specs) or `--move-entries FROM TO --match RE`, refiltering their tests.
  (From the web-json review fixes self-review, 2026-12-15; also io-prototype step 4,
  2026-12-16.)
- [ ] **A20.** `--narrow SPEC`: each entry's smallest set of killing test files, then
  `tools/tests/mutate_mutations.json` narrowed at its next full rerun (about 9 minutes
  loaded to about 3); `--union` and `--append-to` keep the target spec's entry layout
  rather than one line per entry. (From the mutate split's self-review, 2026-12-14.)
- [ ] **A23.** `mutate.py` builds an entry's test target before deciding it is a script
  test, and stops with "test binary not built" rather than building the tree and
  reporting INVALID. (From the workers' self-reviews, 2026-12-13.)
- [ ] **A24.** An entry whose oracle is a compile-fail test skips the generic compile
  pass. (From the web-json review fixes self-review, 2026-12-15.)
- [ ] **A25.** `--presets A,B`: selected entries on two presets in one run. (From the
  showcase self-review, 2026-12-16.)
- [ ] **A26.** `--survivors [--grep]`: the expected survivors citing a plan item. (From
  the small-items sweep self-review, 2026-12-18.)
- [ ] **A27.** A mode running one mutant against every case of a test and naming the
  cases that kill it. (From the 12g cost recovery self-review, 2026-12-17.)
- [ ] **A28.** `--relocate` fixes entries whose quoted line moved in its file. (From the
  11b stream prototype and step 2 self-reviews, 2026-12-18.)
- [ ] **A29.** `--match` searches an entry's `to` text, or its help says which fields it
  searches. (From the 12g T1 race-child self-review, 2026-12-21.)
- [ ] **A30.** `--batch`: several specs' entries run in one build per preset. (From the
  charconv callers self-review, 2026-12-15.)
- [ ] **A31.** Every entry gets a timeout scaled from its oracle, so a hanging mutant is
  killed fast; today only a script mutant's is scaled (36d1ca924). (From the uring
  exchange self-review, 2026-12-18.) What exists (tools batch 9, 2026-12-23): 300 s for a
  "cmd"; for a script's mutant 5 times the baseline, at least 20 s; for a "test" only
  twice its ctest TIMEOUT, 1,200 s by default. Of the 628 mutant runs of "test" oracles in
  the PC's `times.json`, 3 took more than 5 times the baseline and 20 s (96 s for a 14 s
  baseline the longest), so 10 times the baseline's run, at least 60 s, would have cut
  none: pass it as `check.py test --timeout`, which bounds the run and not the build. Seen
  again (a chip on a wire, 2026-12-27): 15 entries of `i2s`, estimated at 42 to 104 s,
  took about seven minutes, with two stretches of two minutes in which none ended.
- [ ] **A32.** Measure the scaled mutant limit's constants (5 times the baseline, 20 s
  floor) under two build-heavy agents' load. (From the mutate tool items self-review,
  2026-12-15.)
- [ ] **A33.** Rerun the old `tools/tests/mutate_mutations.json` entries that `--since
  main` selected but batch 5 did not run (202 selected, about 35 minutes; only the 46
  added or rewritten ran, all killed): `tools/mutate.py --spec
  tools/tests/mutate_mutations.json --since 7dda18a1~1 --quiet` in the background, with a
  timeout over an hour and its output in a file. (From tools batch 5, 2026-12-15.)
- [ ] **A34.** A shared fixture helper for the `tools/tests/test_mutate_*.py` files that
  copies the tool into a temporary repository and, on timeout, terminates the run before
  killing it. (From the mutate-lock tools self-review, 2026-12-15.)
- [ ] **A38.** 17 committed entries prove nothing: their mutants leave a parameter or a
  local unused, and -Werror refuses them (`tools/mutate.py --check-spec` names each since
  A7: bcm2835 11, usb 3, spi 2, sd 1). Give each `to` a use that keeps the fault its `why`
  names (`&& false`, `|| true`, `* 0`), not only a `(void)name`, and run it. (From the
  Windows PC's tools batch 5, 2026-12-23.)
  - [x] The 19 of i2s, rp2350, clocksim, hatproto, gpsdo, nmea, nvme and pwm build and
    are killed. (Batch 6, 2026-12-23.)
- [ ] **A39.** How many of the tree's entries build at all is unknown beyond A38's 36:
  `--check --compile` over every spec, once, in parts that fit the time limits, and what
  it finds repaired. (From the Windows PC's tools batch 5, 2026-12-23.)
  - [x] A sample of five specs (e1000, fat, uri, http3, web-app; 242 entries): 227 build,
    none does not, and 15 of web-app's were not checked (A40). So A38's 36, which
    `--check-spec` finds by reading, may be most of it; a fault of another kind at a rate
    under about 1 in 75 would not have shown. About 2 s an entry on the PC. (Batch 6,
    2026-12-23.)
- [ ] **A40.** `--check --compile` leaves a header's entry unchecked when no object that
  includes it was built in the tree and none names it in an `#include` of its own (26 of
  e1000's 26 until `e1000_test` was built, 19 of http3's 89, 15 of web-app's 46), and
  counts it without saying which. `unit_for` (`tools/mutate/compile.py`) could ask
  `tools/reach.py`'s include graph, which needs no build, and the summary could name
  what to build. (From the Windows PC's tools batch 6, 2026-12-23.)
- [ ] **A63.** `mutate.py --headers-from REV TEST` builds a test against the headers of
  another commit, to show that it fails on the old code: done by hand with a copy of the
  tree in each defect batch. I60 asks the same of a fuzz corpus. (From the fat-create
  self-review, 2026-12-24.) `probe.py --at REV FILE` does it for a scratch program: five
  such builds by hand in `exfat-defects`, and asked for by `usb-frames` as well.
- [ ] **A68.** `mutate.py --spec F --append-to S` checks an entry's filter before it runs it: it
  ran entries that `--check-spec` then refused, whose case names come from a macro. And
  `--estimate` over several specs gives one line for each and the total against the tier's
  limit. (From the 12m drivers-one-call self-review, 2026-12-24.)
- [ ] **A67.** `mutate.py --build-only N OUT` leaves the program built from entry N's mutant,
  to look for an input that tells it from the original: done three times by hand. (From the
  theme and WebAssembly self-review, 2026-12-24.)
- [ ] **A66.** `mutate.py` says when a mutant died only by its test's timeout: "killed" hides
  that the test has no bound of its own. `kernel_bcm_demo` waits so, and costs 175 s at each
  run of its mutant: give it a bound. (From the 12m setup-again self-review, 2026-12-24.)
- [ ] **A65.** `mutate.py`: several replacements in one file by one entry (`"edits": [[from,
  to], ...]`). A mutant that restores an old order has to move a line; one that only copies
  it back survives, since the new line repairs it (`netvsc`, `storvsc`). (From the
  probe-again self-review, 2026-12-24.)
- [ ] **A64.** `mutate.py --check-spec --quotes FILE`: the entries of every spec that quote
  a line changed in FILE since main. An entry of `hello-web` on a line of `dns` stopped six
  gates. (From the protocol-list self-review, 2026-12-24.)
- [ ] **A60.** Rerun the 85 entries of `tools/tests/mutate_mutations.json` that batch 7
  did not run after it moved their oracles (`test_mutate_cli.py`, `test_mutate_proven.py`
  and `test_mutate_contain.py`) off the checkout; one recorded mutant had survived then.
  A sample of 20 over those files and `test_mutate_apply.py` was killed (batch 8, about
  3 minutes). 7 to 30 minutes by estimate, in two or three parts (a run stops itself at
  10): `tools/mutate.py --spec tools/tests/mutate_mutations.json -q --only
  149-153,191,197,202,205,213,214,216,218,220-223,227,229,312,313,315-317,380,390,397,398,400-402,406,306,308-311,318,319,321-326,328-333,335-340,342-347,349-354,381-383,385-389,403,405,239-243,246`
  (the numbers are those of 2026-12-23: later entries go to the end). (From the Windows
  PC's tools batch 8, 2026-12-23.)

Done:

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
  - [ ] The units come from ninja's dependencies: before a test's first build there are
    none, and only the first unit (a direct `#include`) is compiled.
- [ ] **A45.** `mutate.py --oracles-only`: only the entries whose oracle scripts changed
  (`--since main` chose 495 hello-web entries, 2.6 to 12.2 h, when only scripts had
  changed); and `--oracle-rev REV`, an entry run against the test scripts at REV, to tell
  a lost kill from one never made. (12g hwnet, 2026-12-24.)
- [ ] **A46.** `mutate.py --since main` selects by the `TEST_CASE`s whose source changed,
  not by any changed file of the test: one changed helper in dhcp's tests selected all 69
  entries (15 to 37 min), when 4 reached the change. (12g udpsrc, 2026-12-24.)
- [ ] **A47.** `mutate.py --since main` and `--only branch` take their base from the last
  merge of main (origin/main when local main is behind it), or warn: after a merge,
  `--since main` against a stale local main chose all 508 hello-web entries (3.5 to 16.9
  h) and `--only branch` took main's own new entries. (12g display, 2026-12-24.)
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
- [ ] **A50.** `mutate.py --estimate --since BASE` run at a batch's start, so the closing
  selection's cost is known before the work, and a selection by the functions on an
  oracle's path rather than its included files: web-host headers every twin includes made
  most of hello-web's spec count as affected (3.7 to 23.6 h). (12g j display,
  2026-12-26.)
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
- [ ] **A52.** `mutate.py --indices --match TEXT`: the indices of a spec's entries whose
  quoted line or oracle holds TEXT, to rerun those a split moved. (Phase 11 leftovers
  self-review, 2026-12-27.)

## B. check.py test, build and list

- [x] **B62.** `check.py test --users NAME [-p PRESET]` runs the tests of the programs
  that a component is in, as `list --users` picks them, and first says how long they take
  (41 for `dns` on linux-gcc). Both name each test whose script plays the component's peer
  (a class or function of its own named for it, `class DnsServer`), since such a script
  counts its messages: `list --users dns` names `hello_web_now_linux`, which was red for
  two hours after a change to `dns`. (From the self-review of what 300 bad networks found,
  2026-12-27; tools batch 26, 2026-12-28.)
  - [ ] A C++ twin that counts them in one of several tests of one program is not found by
    this: only the test with the shortest name of that program is picked. (Tools batch 26,
    2026-12-28.)
- [x] **B61.** `check.py test A,B,C -p PRESET` runs the names that the preset has and
  lists the others at the end with the presets that have them (a name that none has
  fails), and takes `-k` as `build` and `gate` do. (From the 12m dns-windows and
  kept-and-drive self-reviews, 2026-12-24, as N105 and N84; tools batch 15, 2026-12-26.)
- [ ] **B60.** `check.py run EXAMPLE [-p PRESET]` builds one example and runs it: three
  workers wrote a script for it. (From the 12m storage series self-review, 2026-12-24.)
- [ ] **B4.** What a header change reaches, before a build. (From the 12g page-heap chunks
  self-review, 2026-12-16; also 12g (i1) stack tables and (i3) lists and bitmaps,
  2026-12-16; 13j E8 sweep, 2026-12-14: the census built the whole linux-gcc tree.)
  - [x] `check.py includers HEADER` (units, targets, build steps), `check.py
    affected-tests HEADER` (`--names` for `check.py test`) and `check.py build
    --includers HEADER -k` (a census of what a changed header breaks: those objects
    alone, nothing linked), each for `-p PRESET`, in under 2 s
    (`tools/reach.py`). What they cannot know is on an `[INCOMPLETE]` line. Against what
    ninja recorded for 752 built units of five presets, 16,382 pairs of unit and
    header, none is missed. (The Windows PC's tools batch 6, 2026-12-23.)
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

Done:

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
- [ ] **B29.** `check.py test --component NAME --no-footprint`: a component's tests without
  its footprint builds, for a test-only change. (Phase 11 leftovers self-review,
  2026-12-27.)
- [ ] **B30.** `check.py list --tests` marks which names are ctest cases and which are
  built programs: for web-json it named `web_json_check`, while the case is
  `web_json_check_runs`. (From the 12i batch 1 self-review, 2026-12-28.)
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

- [ ] **C25.** `check.py gate` keeps a `deps` pass by tree hash, so a second gate call on
  the same tree reuses it, and prices a step from a warm tree's time when its outputs are
  built. Splitting a refused `gate hello-web` by preset ran `deps` four times on one tree,
  about 17 minutes. (12g j8, 2026-12-26.)

- [ ] **C24.** `check.py gate`'s estimate prices a step with no time in this worktree from
  another worktree's time for the same step (the freestanding probes and a sanitizer build
  are the same work everywhere), and the deps step from the last `ci.sh deps` when a commit
  followed it. The http2 gate said 10 min 01 s and took 20 min 21 s. (Phase 11 review
  fixes, 2026-12-26.)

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
- [ ] **C22.** `check.py gate A,B,C` runs tidy once over the named components' units: six
  gates in a row tidied the same translation units about ten times over (over 15 min).
  (12g async log, 2026-12-24.)
- [ ] **C23.** After a change to a header a gate tidies every unit of its component, not
  only those that include it: netstack's gate spent 229 s tidying 135 units for 13
  changed. (12g defects, 2026-12-25. The rest is done, compared 2026-12-28 by tools batch
  27: `gate NAME --price` prints the priced steps, of the `.cpp` files only the changed
  ones are tidied, and a passed `deps` is not repeated on the same files.)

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
- [ ] **C63.** A gate step says how many things it checked and fails at 0, in one place
  (`step` in `tools/gate.py`): today each script has a rule of its own, and a new step can
  forget it. Input: the count in a script's last line. (From the gate-windows self-review,
  2026-12-24.)
- [ ] **C64.** `check.py list --presets NAME`: the presets that have a component and its
  tests. A scratch program answered it for C62. (The same self-review.)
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
- [ ] **C70.** `check.py gate --only STEPS` lists the component's targets that no chosen step
  built, with their presets. `--only release,lint` passed for an example that no hosted
  compiler takes, and main's Linux builds broke. (From the cpu-defects self-review,
  2026-12-24.)
- [x] **C69.** `check.py gate` runs the checks of seconds (`boards.py check`,
  `check_deps`, `usage.py check`, the release check) before clang-tidy, the builds and the
  tool tests of `deps`, and stops there, also with `-k`; the changed examples run
  carelessly before the tests, and with `--only early`. Two gates of minutes ended on such
  a check. (From the firmware-guides self-review, 2026-12-24; that a gate says how far
  origin/main is ahead landed with tools batch 15; the rest with batch 27, 2026-12-28.)
- [ ] **C68.** `check.py test --affected HEADER[,..] [--exclude REGEX]`: builds and runs the
  tests that use a changed header, which `affected-tests` only names. Its size on the preset
  first, against the tier's limit: `executor.hpp` has 426. (From the executor-defects
  self-review, 2026-12-24.)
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
- [ ] **C5.** Gate stage and aggregate results persist apart from the owning session:
  agent, handle, PID, revision and input identity, completed stages, start and end,
  monotonic elapsed and exit; a log-write interval is not elapsed time, per-stage passes
  are not an overall pass, and a live job is not restarted to recover output. (From the M5
  native HTTP continuation self-review, 2026-12-19; also counted-parts and adjacent
  receive, 2026-12-20: a first log interval of 970 s against a 288.86 s stopwatch;
  parser experiments, 2026-12-20; selected source waits, 2026-12-21: a 590.15 s
  log-write interval, no stopwatch; selected exchange sources, 2026-12-21: 737.79 s;
  native capacity, 2026-12-21: 183.25 s, deps 108.2 s, tidy 17 units 9.2 s.)
- [ ] **C7.** A gate checks the generated files first: the indexes before `ci.sh deps`'s
  slow steps, and it goes on past a deps failure that is only a stale `PLAN.md`. (From the
  12g request counts self-review, 2026-12-17: a stale decision index failed a
  three-minute gate; also uring exchange, 2026-12-18.)
- [ ] **C10.** A compact Tidy ownership explanation from the existing compile, Ninja and
  CTest metadata: profiles, command variants, missing header graphs, contract owners and
  current passed coverage, exceptional sources, selected-TU counts and actual lint-cache
  reuse reasons (a compiler-cache hit is not a Tidy-cache hit). Reuse existing helpers.
  (From the tidy target self-review, 2026-12-19; also M5 TAP/holes, 2026-12-20: HTTP's
  189 TUs took 238.0 s, and a repeated 32-TU gate 85.8 s despite an unchanged-source
  cache.)
- [ ] **C11.** Compile and tidy every translation unit that includes a header, from the
  compile database, without ninja: `check.py tidy FILE...` and `check.py syntax HEADER`
  (`-fsyntax-only`). (From the 13j E8 redesign-core self-review, 2026-12-14; also
  network-headers split, 2026-12-14: forks' syntax checks took about 15 minutes each at
  load 22 to 31.)
- [ ] **C12.** `check.py lint` routes tidy for a source missing from linux-clang's compile
  database to a preset that has it, replacing the `TIDY_CROSS` entries, and a tidy
  failure on a cross-only source names `TIDY_CROSS`. (From the 13j E4 self-review,
  2026-12-13; also 13j E5, 2026-12-13.)
- [ ] **C13.** `.clang-tidy`'s `HeaderFilterRegex` names `drivers/`, which does not exist
  (`'.*/(libraries|drivers|platforms)/.*'` at bb844ffd4), so tidy never reports in `hal/`
  headers: name `hal/` and ratchet the backlog it surfaces. (From the workers'
  self-reviews, 2026-12-13.)
- [ ] **C14.** 13h B15's tidy half: a full `readability-non-const-parameter` run against
  a fresh compile database, then enable it; a sampled tidy_size.py that refuses a stale
  database; `source_lint.py --survey CHECK [N]` for tuning a check. (From the workers'
  self-reviews, 2026-12-13.)
- [ ] **C15.** `check.py lint` on a `.c` file under `tools/` formats it or says it skipped
  it (today it prints "no changed C++ sources" and passes). (From the kernel_vm.py
  self-review, 2026-12-22.)
- [ ] **C16.** `check.py lint --format-only` skips deleted paths instead of crashing, and
  formats C++ under `research/` too (then format research/web-minimal-api/). (From the
  12d HTTPS-on-host self-review, 2026-12-14; also web minimal-API research, 2026-12-13.)
- [ ] **C19.** The source checks and the size rule read what follows a function with a
  requires-clause. (Found by the PC's lead; the PC's tools batch 6, 2026-12-23.)
  - [x] The body after `void f() requires X` was taken for an initializer that runs to the
    next `;`, so later members were lost, and a `private:` with them; a
    requires-expression's or a concept's body counted as a function's. Now 499
    declarations stand where 233 wrong ones did, in the whole tree. Two ratchet entries
    went (`pipelined_client::request` is private; `e1000/nic.hpp` has 326 of its 678 lines
    in bodies), and 13 findings in code already on main were recorded.
  - [ ] Those 13 names, each given a word: `t` of `gpio_bank::pin::wait_edge` (bcm2835);
    `t` of `wait_edge` and of `wait_level`, `b` and `t` of `level_awaiter`'s constructor
    and `h` of its `await_suspend` (rp1); the local `p` of `split_send` and of
    `split_ended` (dwc2); `p` of `allocator_ref::deallocate`, `d` of
    `local::atomic::fetch_sub`, `a` and `b` of its `compare_exchange_strong` (allocators);
    `n` of `bounded::resize` (json).
  - [ ] A default argument in braces (`wait_edge(io::cancel_token t = {}) noexcept`) still
    cuts the head: `size_check.py` names that function `?`.

Done:

- [x] **C77.** The release check's `freestanding` names a component that has only headers and
  that no freestanding probe or board example includes, directly or through other headers
  (`tools/check-release/probe_checks.py`): `stability` had never compiled for 32 bits. It
  reads includes, so a template that a probe includes and never instantiates passes. (The
  Windows PC's tools batch 12, 2026-12-25; from the 12m time-readings self-review.)
  - [ ] The eight held in `tools/check-release/ratchet.json` get a probe: `clocksim`,
    `gheap`, `sciosense`, `sdio`, `sifive`, `spi-nor`, `tls-stream`, `topology`.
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
- [ ] **C26.** `check.py gate` refused at its budget suggests the split by `--presets` that
  fits, not `--yes`; and its estimate counts a cold preset (none built since the last
  merge) at its cold build time. (From the 12g leftovers 3 self-review, 2026-12-27.)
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

- [ ] **D31.** `footprint.py diff --symbols` truncates names and folds a coroutine's
  `.resume` and `.destroy` together: show the suffixes and whole names. (From the 12g
  close-(i) self-review, 2026-12-24.)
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
  - [ ] The targets of a diff without naming them: every image of a preset, every preset
    of an image (`--all-presets`), or a file of witnesses.
- [x] **D2.** `footprint.py diff` and `insn.py --base-rev` default to the merge base with
  main, and say when a named base is not an ancestor or is older than the merge base (a
  diff against a moved main counts main's own changes as the branch's) (2026-12-23;
  `tools/merge_base.py`). (From the HTTP/3 batch self-review, 2026-12-22; also 12g names
  and async frames, 2026-12-15, as `diff-main TARGET`; tools batch 5, 2026-12-15: a diff
  showed only main's drift; 12g IPv6 coverage and mDNS address-line, 2026-12-16; 12g (h),
  2026-12-17.)
- [ ] **D4.** Diff two chosen states: `diff --base REV --head REV TARGET`, both built in
  scratch worktrees (a feature's cost from before its first commit); `--patch FILE` on
  the head and `--base-patch FILE` on the base (a synthetic "feature removed" baseline);
  a `--mutant` mode, so a zero-cost claim (delete the call, rebuild, compare) repeats in
  one command. (From the 12g T1 boundary-chain self-review, 2026-12-21: the T1
  pay-for-use worker applied and reverted a patch by hand three times; also 12g
  event-log wiring, 2026-12-15.)
- [ ] **D5.** `footprint.py diff` keeps, optionally, what it measured: inputs, hashes,
  compile provenance (revision plus any dirty patch, compiler and configuration, actual
  dependency inputs), every physical section before temporary cleanup (`--workdir` today
  names a directory removed afterward), padding and unwind apart, a complete
  allocated-section size map with signed deltas, zero-sized labels apart, literal
  equality told apart from no positive allocated cost, each program's `frames.py diff`
  line, GCC's numbered local constants (`C.2507.0`) treated as equal, and a binary older
  than its sources refused. Extend this command; no capture.py. (From the counted-parts
  self-review, 2026-12-20; also adjacent receive, 2026-12-20: 17 ELFs and six manifests
  kept by hand; parser experiments, 2026-12-20: split code grew 112 text and 16 unwind
  bytes while padding shrank 128; native TCP close, 2026-12-20; selected source-wait,
  2026-12-21: raw baselines deleted despite `--workdir`; selected exchange-source,
  2026-12-21: four default pairs matched, 32 GCC and 29 Clang sections; native capacity,
  2026-12-21: `.eh_frame` shrank four bytes and two zero-sized labels were renamed; HTTP
  source-bindings, 2026-12-21: a refused build left a stale binary measured.)
- [ ] **D6.** Growth no symbol accounts for is named: the padding a section grew by (the
  bytes between symbols before and after, and the aligned symbol whose gap changed most)
  and unsized `.rodata` contributions per input section. (From tools batch 5,
  2026-12-15: qemu-aarch64 `.text` +2,108 against symbols +864 was +1,312 of padding
  before the 2 KB-aligned `vtr_a64_vectors`, found with `llvm-nm -S`; also HTTP/3
  follow-ups, 2026-12-22: 4.6 KB of hello_web's growth had no symbol.)
- [ ] **D7.** Aliases counted once: symbols that share an address and size count once in
  `footprint.py` and `readme_image.py`, and `diff --symbols` labels its totals as
  name-summed, apart from section sizes and distinct-address code bytes (the existing
  `check --alias` validates shared addresses but not the totals). (From the minimal
  no-fetch self-review, 2026-12-19: GCC's two constructor aliases name one 99-byte
  implementation; also 12g T1 race-child, 2026-12-21: an alias added +91 bytes on paper,
  0 of `.text`.)
- [ ] **D8.** Where several symbols share an address, a regex matches against all of
  their names (a hole in `--atomics-only-in` gates). (From the Windows PC's StorVSC, heap
  round 2 and over-aligned frames notes, 2026-12-22.)
- [ ] **D9.** Which programs link some code, before building any to diff: `footprint.py
  links SYMBOL IMAGE...`, the built binaries that link a symbol (tools/footprint/
  linkers.py SYMBOL_REGEX), and `footprint.py witnesses OPTION`, the programs with and
  without an option. (From the web::h3 batch self-review, 2026-12-22; also tools batch 5,
  2026-12-15: the dual connector is in `hello_web_events6`, not `hello_web`; 12g T1
  boundary-chain, 2026-12-21: two +0 builds of images that never linked it; 12g arena,
  2026-12-16.)
- [ ] **D10.** One line per image: `.text`, Berkeley text, data, bss and `.efi` size, with
  `--against REF` for before and after in one table, and a `diff --summary` of the section
  deltas and the ten largest symbol changes only (`footprint.py report BINARY...` prints
  section sizes per binary today). (From the 12d Intel NICs self-review, 2026-12-14, as
  tools/footprint/sizes.py; also 12d web-app router, 2026-12-14; 13j E6, 2026-12-14, as
  tools/size/image_sizes.py `--compare`; tools batch 5, 2026-12-15; 12g (i3) lists and
  bitmaps, 2026-12-16.)
- [ ] **D11.** Attribution: a library's share of an image from the link map
  (tools/footprint/by_library.py), text bytes per namespace, `footprint.py report
  --component NAME` (a component's text by object and symbol), `diff --group` subtotals
  by feature; `map_sizes.py` promoted from `research/cxx-exceptions-rtti-noos/` to
  `tools/footprint/`. (From the 13j E4 self-review, 2026-12-13; also 13j E5, 2026-12-13;
  12d web-app router, 2026-12-14; 12d json, 2026-12-15; 12g /now JSON, 2026-12-16.)
- [ ] **D12.** Names folded so a diff is short: `diff --by-template` groups a diff's
  symbols by template (a doubled instance, QUIC's second `tls::server`, shows as one
  line), and `--fold-renames` pairs symbols that differ only in a config-namespace suffix.
  (From the web::h3 batch self-review, 2026-12-22; also 12g page-heap chunks,
  2026-12-16.)
- [ ] **D14.** `footprint.py diff` ignores the throwaway-credential arrays each configure
  regenerates (`web_app::credentials::intermediate`, `leaf`). (From the network-headers
  split self-review, 2026-12-14.)
- [ ] **D15.** `footprint.py bss IMAGE [--top N] [--match RE]`: the largest static
  objects. (From tools batch 5, 2026-12-15: the 0113 record took every figure from `nm`
  by hand.)
- [ ] **D16.** `footprint.py absent NAMESPACE -p PRESET IMAGE` reads the `.efi` and the
  `.map` as well; on an ELF, `footprint.py check IMAGE --forbid REGEX` does it already.
  (From tools batch 5, 2026-12-15: the `parse` worker ran `nm` on three files.)
- [ ] **D17.** A runtime and link-selection report taking a preset, target, binary and map
  paths and an expected capacity: the generated option order and final GC selection,
  whole-archive ranges, wrap providers, archives, retained members, capacity symbols and
  sections. Symbol presence alone does not prove coverage. (From the M5 trace-lifetime
  self-review, 2026-12-19; also no-GC probe, 2026-12-19.)
- [ ] **D18.** A code-size proxy without an image build: compile one image source (as
  `hello.cpp`) against an overriding include directory and report its symbols, so a
  prototype's cost reads in seconds. (From tools batch 5, 2026-12-15, 12d's analysis.)
- [ ] **D19.** tools/footprint/symbols.py: an image's symbol-table size, raw and
  front-coded. (From the exception-traces research self-review, 2026-12-14.)
- [x] **D20.** `footprint.py diff` removes its temporary base worktree when stopped, and
  the next run one that was killed (2026-12-23, with D1: `tools/build_at.py`). (From the
  JSON loose-ends self-review, 2026-12-16: a PAUSE left `/tmp/footprint-base-*` registered
  as a worktree.)
- [x] **D21.** `footprint.py diff` says whether each side was rebuilt: a base is `built` or
  `kept`, and the build here says its steps or `up to date` (2026-12-23, with D1). (From
  the web-json review fixes self-review, 2026-12-15.)
- [ ] **D22.** `footprint.py diff --changed`: diff only the images whose sources include a
  header the branch changed. (From the RTC time-quality self-review, 2026-12-16.)
- [ ] **D23.** tools/size/stack_usage.py: per-function stack frames at a preset's flags,
  to back READMEs' stack claims. (From the charconv review self-review, 2026-12-15.)
- [ ] **D24.** tools/footprint/runtime_bytes.py. (From the 13j E6 self-review,
  2026-12-14.)
- [ ] **D25.** `check.py list --footprint NAME`: the footprint tests that measure a
  component, generated ones (`vtr_library(FOOTPRINT ...)`) included, and whether each
  has a byte budget or only require and forbid lists. (From the 11b held-response
  self-review, 2026-12-21.)
- [ ] **D26.** `footprint.py same --bytes`: compare two images byte for byte (`--same`
  compares sections and symbols only). (From the 11b app buffer waits self-review,
  2026-12-21.)
- [ ] **D27.** No gate passes `--max-text` yet: a budget on a program that opts out of
  the `raise` hook (hello-web's images, an example's), set from its measured `.text` plus
  a margin. (From the 12d error-handler self-review, 2026-12-14; needs the images built.)
- [ ] **D29.** `footprint.py targets [-p PRESET]`: the image and program names `diff`
  accepts. (From the M5 HTTP-versions self-review, 2026-12-23.)

Done:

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

- [ ] **D32.** `footprint.py diff --symbols --group NAME=RE`: one total per symbol group,
  such as the hot and the cold paths, instead of summing the matched symbols by hand.
- [ ] **D33.** `footprint.py diff` prints the call and inlining changes of its largest
  changed symbols on the first run: three of five 4-to-5-minute diffs bought what one
  `--disasm` read would have shown. (12g hwnet, 2026-12-24.)
- [ ] **D34.** `footprint.py diff --symbols` tags each line with its section (text,
  rodata, data, bss): half of hello_web's +72 KB was one `.bss` static, found only from
  the section totals. (12g display, 2026-12-24.)
- [ ] **D36.** `footprint.py diff --section NAME` gives a named section's bytes (`.vtrn`, the
  name table), and the diff prints where the base build's images are kept. (From the 12g
  leftovers 3 self-review, 2026-12-27.)
- [ ] **D35.** `footprint.py diff` warns, or fails, when the sources it builds change
  during its run: a diff spoiled by an edit mid-build was taken for the batch's cost. (11
  h2 fixes, 2026-12-25.)

## E. ci.sh, tiers and the deps stage

- [ ] **E30.** Tests chosen by their history (the owner, 2026-12-26; their words in
  `plan/rules.md`, "Tests chosen by their history"): a record of every ctest and mutation
  run, statistics over it, and `ci.sh sample 5m`, a budgeted run of what the history says
  is most worth running, mutation entries included. Linux lead, building it in
  `tools/ci/` and `tools/mutate/`.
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
  - [ ] **The rotation's cost:** `stats --mutations` with 300 simulated samples (25 days
    at 12 a day) took 47 s over 15,693 entries, fingerprints included, and says "more
    than 300 (... 10438 still not run at their code then)"; the longest wait it found was
    27.7 days. A ranking that is kept from sample to sample (only the picks' facts change,
    apart from the clock and the jitter) would let it run to the end.
  - [x] **The outer verdict** names `ci.sh sample Nm --preset linux-gcc --tests-only
    --unreached` beside the dependents it did not reach, N the predicted minutes of
    reaching them, at most 20. runs.json keeps them.
  - [x] **The real sample:** `ci.sh sample 5m --preset linux-gcc --seed 42` in a worktree
    with no linux-gcc tree picked 117 of 18,752 items, predicted 285 s: one test in the
    waited part (aarch64_bench_smoke, 180 s predicted, 302.9 h waiting), 6 tests and 110
    entries by priority, none settled (nothing was at its code). All 117 ran and passed
    or were killed (one expected survivor) in 81 s of the 300; the store holds 117 rows
    from it, each with its snapshot.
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
  - [x] **Wiring into the tiers** (the Linux lead, 2026-12-27): outside them. The lead
    runs `tools/ci.sh sample 5m` after each merge whose outer tier passed, while no
    build-heavy worker runs, and `sample 20m` when the machine is otherwise idle
    (`merge-worker`, section 3). The alternative, a sample filling outer's leftover
    budget, would make every outer run take its whole 20 minutes and change what outer
    guarantees. At 5 minutes a sample, rotation through the corpus is about 74 days (the
    E30 self-review); the price ratio above and the idle 20-minute samples are what
    shorten it.

- [ ] **E31.** After a tree-wide change (`cmake/vtr.cmake` and the like), the dependents
  stage takes every component in manifest order, so the components whose own files changed
  since the last completed run (the branch's) can sit behind unrelated ones: 66 of 180
  were tested and the changed `dns`, `web-host`, `hello_web`, `tls-stream` and `http2`
  groups were left among the 114 unreached. Take distance-0 components (their own files
  changed) first, then the rest by distance and manifest order. (From the live-waits
  self-review, 2026-12-28.)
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
  - [x] When every file changed since origin/main is a document (`*.md`), it leaves out
    the configure with the four checks that read linux-gcc, and the tool tests that read
    no document, each on a `[skip]` line with its reason (`tools/ci/deps_reach.py`).
    Everything runs for any other file, a mutation spec included, when git cannot tell,
    when nothing changed, in a CI run, and with `ci.sh deps --full`. The list of the
    tests that read documents is checked by every full run (`tools/ci/unit_tests.py`
    records what each test opens). The checks that read the sources alone run before the
    configure. (The Windows PC's tools batch 6, 2026-12-23.)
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
- [ ] **E70.** `footprint.py diff` names alignment as such: a kernel image's `.text` moves in
  steps of 2,048 bytes, so 96 bytes of symbols read as 2,048. (From the same self-review.)
- [ ] **E72.** `check.py gate` and `precheck` refuse a file that git ignores inside a
  component's directory, by name and with the ignoring line: 14 test certificates (`*.pem`)
  were never committed, so every gate passed in the worker's tree and two tests failed in
  every other. (From the merge of 12m batch 6, 2026-12-24.)
- [ ] **E73.** `check.py gate` compiles each public header of a component alone, on both
  compilers: `own_certificate.hpp` did not, and only an example showed it. (From the security
  calls' self-review, 2026-12-24, as the next two.)
- [x] **E74.** `check.py test A,B` runs the names that it knows and fails at the end for
  the others; for a program that has a test `NAME_runs`, the message says so.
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

- [x] **E71.** `check.py precheck` takes the `compiler-contract:` label of a test that has to
  fail to compile, as the outer tier's tidy does (`contract_sources` in
  `tools/gate_checks.py`).
  (The Windows PC's tools batch 12, 2026-12-25; from the theme library's report and the arena
  self-review, 2026-12-24.)
  - [ ] `theme`'s CMake file still has an object target that is never built, only to satisfy
    the old check: it can go.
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
    - [ ] Measure the margin loaded (the item's "measure it loaded"; needs the build
      slot): a cold outer run after a `failure.hpp` comment, `CCACHE_DISABLE=1`, under
      `tools/perf/lock.py` beside a `check.py build -p linux-clang` load: `tools/ci.sh
      outer`; it must end inside 1,200 s, and its `linux-gcc-dependents` line's predicted
      against actual round times say whether 1.5 holds. Then a tree-wide one (a comment in
      `cmake/vtr.cmake`).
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
    - [ ] Predictions take a ccache hit's cold cost from the tree's mean compile (10.4 s
      on linux-gcc, 376 of its 1,335 compiles last recorded as hits): a per-command
      record of the longest time each command took (`build/ci-state/`) would price them
      from their own history.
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

    | stage | build CPU-s | build s | tests s |
    |---|---|---|---|
    | linux-gcc | 14,014 | 1,752 | 350 |
    | linux-clang (×1.64 gcc) | 23,250 | 2,906 | 174 |
    | linux-asan (×7.55 from 10 real compiles: not credible) | 98,394 | 12,299 | 1,959 |
    | linux-aarch64 | 7,867 | 983 | 1,728 |
    | kvm-x86_64, -1core | 3,273 | 409 | 379 |
    | qemu-aarch64, -kernel | 4,603 | 575 | 260 |
    | qemu-cortex-m, qemu-riscv32 | 739 | 92 | 14 |
    | linux-tsan, linux-fma | 565 | 71 | 34 |
    | linux-fuzz (whole tree before; its targets now) | 7,179; 1,484 | 897; 186 | 185 |

    Calibration: linux-gcc's cold build predicted 1,754 s against 1,589 s measured. With
    linux-asan at a credible two to three times gcc (28,000 to 42,000 CPU-s; measure it),
    the builds alone are 10,500 to 12,300 s and the tests 3,100 to 5,000 s, before tidy
    (about 1,000 s), release, packages, standalone and boot-netns (about 400 s): four to
    five times the budget. linux-gcc and linux-clang's builds alone (4,658 s) are over it.
    Levers, with their estimated saving:
    - [x] fuzz builds its 74 fuzz targets alone, not the tree: −711 s (1,484 of 7,179
      CPU-s); each target's seconds are its share of 180 s at 8 at a time (20 s today,
      at most 74 × 20 / 8 = 185 s; a tree with more targets gives each less, never under
      5 s) (2026-12-24; `fuzz_targets`, `fuzz_seconds` and `stage_build(named=)` in
      `tools/ci/run.py`; `tools/tests/test_ci_run_stages.py`, `test_ci_run_select.py`;
      `tools/tests/ci_run_mutations.json`, 12, all killed).
    - [ ] linux-clang builds at `-O2` (RelWithDebInfo), linux-gcc at `-Og` (E16): one
      compile alone under a load of 5 to 16 took 88 s at `-O2`, 60 s at `-Og` and 40 s at
      `-O1` (`http_test.cpp`), 126 s and 64 s at `-O2` and `-Og`
      (`tls/tests/connection_test.cpp`). A last-line clang preset at `-Og` would save
      about 1,000 to 1,400 s; not done: a preset a developer uses is not changed to fit a
      tier, and the last line is the only run that compiles the whole tree optimized on
      x86-64, where optimizer-dependent defects show.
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
    - The last line's plan, cold, at 8 jobs (`tools/ci/cost.py`'s prices over each stage's
      scope on main's trees, 2026-12-24; build s = CPU-s / 8, tests at
      `CTestCostData.txt`, the longest test bounding a stage):

      | stage | tests | build CPU-s | build s | tests s | stage s |
      |---|---|---|---|---|---|
      | format, regenerate, deps-full, compliance | | | | | about 200 |
      | linux-gcc, whole tree | 1,341 | 14,511 | 1,814 | 350 | 2,164 |
      | linux-clang, own | 608 of 1,328 | 14,915 | 1,864 | 65 | 1,929 |
      | linux-asan, own (gcc's 8,551 CPU-s for the same targets, times 2 to 3) | 595 of 1,309 | 17,100 to 25,650 | 2,140 to 3,210 | 486 | 2,630 to 3,700 |
      | linux-tsan, linux-fma, own | 19 | 565 | 71 | 34 | 105 |
      | kvm-x86_64, qemu | 133 of 262 | 2,319 | 290 | 111 | 401 |
      | kvm-x86_64-1core, qemu | 79 of 180 | 558 | 70 | 143 | 213 |
      | qemu-aarch64, qemu | 61 of 162 | 1,398 | 175 | 101 | 276 |
      | qemu-aarch64-kernel, qemu | 106 of 194 | 2,867 | 358 | 63 | 421 |
      | qemu-cortex-m, qemu-riscv32, qemu | 64 of 150 | 681 | 85 | 14 | 99 |
      | linux-aarch64, arch | 131 of 1,042 | 911 | 114 | 553 (`fmath_test` alone) | 667 |
      | fuzz, its targets, 180 s | 74 | 1,484 | 186 | 185 | 371 |
      | tidy, one command per source (unmeasured cold) | | | | | about 800 |
      | boot-netns, release, packages, standalone, interop-runner | | | | | about 400 |
      | **total** | | | | | **10,700 to 11,750** |

      Over the 3,600 s by 7,100 to 8,150 s, about three times. The largest stages:
      linux-asan (its ratio is unmeasured), linux-gcc's whole tree, linux-clang,
      the six images together (1,410 s), tidy. linux-gcc's whole tree and the stages
      before it alone take about 2,360 s, leaving about 1,240 s for every other stage,
      whose builds and tidy alone need 6,150 to 7,200 s.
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
    - [ ] Unity builds (`CMAKE_UNITY_BUILD`) cut the repeated header parsing that
      dominates these compiles; unmeasured, and the probe build failed on file-local
      names in charconv, http, web, x509, http3, hyperv, the netstack test variants, the
      hello-web twins and m1_sim_https. A source batch: rename those names, then measure.
    - [ ] Stages side by side: only those not bound by the CPU gain (the QEMU tests wait
      on guests), perhaps −300 s; unmeasured.
    - ccache is not a lever: "cold builds included" (the owner, 2026-12-23) prices every
      compile as a miss. Even warm, the stages the old logs time add up past the budget
      (linux-aarch64 2,466 to 2,726 s, linux-gcc 826, linux-tsan 580, linux-fma 680).
    - [x] `fmath_test` takes 552 s under qemu-user (linux-aarch64), a test over a
      minute: it bounds that stage; a smaller size there would take it to the stage's
      next longest, `gpsdo_test` (372 s), then `sync_rings_test_3` (261 s). Filed as
      phase 13h's F14, for a build-slot batch (2026-12-24).
    - [ ] Measure with the build slot, `CCACHE_DISABLE=1`, under `tools/perf/lock.py`:
      `cmake --preset linux-asan -B build/asan-cold && time ninja -C build/asan-cold`
      its time and `build/asan-cold/.ninja_log` replace the asan row's ratio.
  - [ ] The `m1_sim_props` labels have no mutation: the oracle needs a fresh configure
    (a configured tree's tests name their built program).
  - Top translation units on linux-gcc, cold at eight jobs beside the rest (edge seconds,
    four to five times their time alone): `tls_connection_option_test` and
    `tls_connection_test` (`connection_test.cpp`, 134 and 128), `hello_web_memory` (118),
    `hello_web_sim` and `hello_web` (`hello.cpp`, 104 and 97), `fmath_test` (94), the
    hello-web hyperv twin's `twin_https.cpp` and `twin_h3.cpp` (85 and 83), `http_test`
    (79), `quic_tls_test` (77). None is out of line with its siblings by more than its
    variants: no single file's fix is a real gain.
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
  - [ ] The dashboard cases ran on Windows' headless Chromium shell only (1208, through
    a relay: the PC has no Linux one). Run them once where Playwright's Linux shell is
    installed; `ci.sh deps` does that, and on the PC it skips them.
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

## F. plan.py, indexes.py, decisions.py and adhoc.py

- [ ] **F2.** `decisions.py governs` for one record and as a diff: `--write NNNN`, record
  selection for normalization, write, check and diff output, and `--diff`, so a rewrap is
  told apart from a real change. Keep `decisions.py check` as the coverage check. (From
  the 13j E1 self-review, 2026-12-13; also M5 contract verdict, 2026-12-20: adding 0119
  normalized 23 records, and the unrelated sorting had to be reverted; the Windows PC's
  13g and 13i self-reviews, 2026-12-22; 12m setup-again, 2026-12-24: 40 records reverted
  by hand. Until it is done, `--write` without a number refuses.)
- [ ] **F3.** A decision record that retires a concept lists the retired phrases on a
  `Retires:` line, and `tools/decisions.py check` fails on a new hit outside history
  (`plan/history.md`, `plan/done/`, `plan/reviews/`, `plan/self-reviews/`, CHANGELOGs);
  also settle whether the Governs check covers `plan/`. (From the workers'
  self-reviews, 2026-12-13: three "cannot be armed" texts survived 0093's sweep.)
- [ ] **F4.** `tools/decisions.py` exempts the area READMEs (`libraries/<area>/README.md`)
  from the Governs rule as it exempts the top-level indexes; then restore their decision
  citations. (From the workers' self-reviews, 2026-12-13.)
- [ ] **F5.** `tools/indexes.py declare REPORT PREFIX`, so a new review's `Index:` line is
  one command, and the index validation reports declared finding ids missing indexed
  headings, inline plausible findings included, where they can be told from ordinary
  references. (From the workers' self-reviews, 2026-12-13: 84 Read and Edit calls for 42
  reports; also M5 prototype review, 2026-12-20.)
- [ ] **F6.** `plan.py move --batch FILE` (every move in one pass, no driver script) and
  `--prune` (drop the "From" bullets and headings a move empties). (From the plan
  reorganization self-review, 2026-12-17.)
- [ ] **F7.** `plan.py check` notes "Done" and "Started" status rows that disagree with
  the counts, and with `--milestones` fails an open phase in no milestone row, in two, or
  only under a range row; `left --ids` takes the review-id prefixes from `indexes.py`'s
  report declarations. (From the plan What's left self-review, 2026-12-14; also plan
  reorganization, 2026-12-17.)
- [ ] **F8.** `plan.py sections PHASE` (open and ticked per heading) and `plan.py moves
  FILE` (a proposal's anchors unique, each phase's count after its moves). (From the
  reorganization self-review, 2026-12-14.)
- [ ] **F9.** `plan.py add-sub "PARENT LINE" TEXT`: a sibling sub-item at the right depth.
  (From the 0114 step 3 self-review, 2026-12-17.)
- [ ] **F10.** tools/plan/split.py (the reorganization's scratch split and verify scripts
  promoted): moves a fully ticked subtree to `plan/done/` with its stub, verified by a
  line multiset, writing into the checkout as `plan.py write` does. (From the plan
  reorganization self-review, 2026-12-14.)
- [ ] **F11.** `plan.py move --write` leaves `tools/plan.py write` and `tools/indexes.py
  write reviews` to the caller (it prints them); a move into a section ending in a fenced
  block, or whose item holds one at its own indentation, is untested. (From the plan
  reorganization self-review, 2026-12-14.)
- [ ] **F12.** `tools/plan/move.py` splits into find and move, and
  `indexes.plan_citations` takes in-memory texts, so a move's state check drops from about
  4 s to under 1 s. (From the plan find/move tools self-review, 2026-12-15.)
- [ ] **F13.** `adhoc.py list`'s worktree field is checked against Git's worktree
  registry: at main 3040b62d it reported no worktree for the active `vtune-profile`,
  while `git worktree list --porcelain` showed it at /tmp/vtr-vtune-profile. Keep a
  fixture whose worktree directory differs from the branch name; tell absence from an
  unsupported lookup. (From the upkeep after TAP audit, 2026-12-21; evidence then in
  /tmp/vtr-m5-upkeep-after-tap-adhoc.log and its worktrees.log.)

Done:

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

- [ ] **F14.** `plan.py move`'s default label is one 90-column line (the parent's first
  clause), and its dry run prints the label's length; a batch dry run for many moves.
  `plan.py close "FIRST LINE" --reason R --alt A` ticks an item with the standard
  "Closed without the change" sentence, wrapped at its indent, and refuses a first clause
  still starting "partial:" or "untested". `decisions.py item NNNN N` prints one
  numbered item of a record. (M5 audit apply, 2026-12-24.)
- [ ] **F15.** `decisions.py renumber` prints each line it changes and leaves alone a
  citation of another record with the same number (one in `plan/claims.md` naming the
  PC's 0238 was rewritten to the renumbered record's). (12g async log, 2026-12-24.)

## G. Docs, release and source checks

- [x] **G60.** `ci.sh release` checks the Windows components too: 12l's batch 13b fixed what
  six of the eight failed, and `chosen` in `tools/check-release/check_release.py` takes
  every preset's components in a whole run. (C62, 2026-12-24.)
- [ ] **G64.** `usage.py status` asks for the `today:` line of each component in the batch's
  notes (what the reader uses without the library, with numbers or why not); a missing one
  is not `ok`. (From the usage-windows self-review, 2026-12-24.)
- [ ] **G61.** `compliance.py check` takes ctest names from a configured linux-gcc alone
  (`tree_names`): a row that names a test of another preset whose name no source spells out
  is reported as missing, and without that build no target name is checked, which a note
  says. `check_release.read_presets` has every preset's names with no build. (C62,
  2026-12-24.)
- [ ] **G62.** `source_lint.py --prune` drops the ratchet entries of a file that git does
  not track yet (`prune` takes `tracked_files` as all there is), so the order that
  `.claude/rules/headers.md` gives for a split loses the debt it just moved. To see it:
  `split_header.py` on a header with a `short-name` entry, then `source_lint.py --prune`
  before `git add` of the new `detail/` file: its entries are gone from
  `tools/lint/ratchet.json`, and the next lint reports the names as new. It should count
  untracked files that are not ignored, or refuse while an entry's file exists untracked.
  (12l math-defects, 2026-12-24.)
- [ ] **G63.** `consumer_every_library` compiles the public headers of hal/windows and
  `vtr/throw_trace/microsoft_abi.hpp` too, on windows-clang, with the compiler's
  extensions on and off as on Linux; the `native` components on their own presets.
  (12l math-defects, 2026-12-24.)
- [ ] **G2.** Headroom before an edit: `size_check.py` and `source_lint.py` report each
  file's and function's size against its limit or entry (`--headroom COMPONENT`,
  `--report`), not only `[ok]`, which they also say at exactly the limit. (From the
  workers' self-reviews, 2026-12-13, so a brief can say "split first, as a move"; also
  exfat benign-sets, 2026-12-13, as tools/size/headroom.py; 13j Block devices,
  2026-12-14: three headers went past their limit; 12g (i1) stack tables, 2026-12-16;
  11b unfinished-status, 2026-12-21.)
- [ ] **G3.** Untracked files are said, not passed over: `compliance.py` says when a cited
  test file is not tracked, `decisions.py` reads the working tree or warns, and lists the
  records it read new since main; `check_release` reads untracked, non-ignored files (or
  the gate warns first); `lint --format-only` reports the untracked files it skips. (From
  the HTTP/3 follow-ups self-review, 2026-12-22; also the workers' self-reviews,
  2026-12-13: `decisions.py` passed before a commit and found 29 problems after; RP1
  PWM, I²S and ADC, 2026-12-14; exception-traces research, 2026-12-14.)
- [ ] **G4.** A removed-names sweep, `tools/removed_names.py NAME...`: each remaining
  reference outside history, one line each, grouped by kind (code, CMake, docs, plan),
  run before the first gate. (From the L1/L3 batch self-review, 2026-12-22; also 0114
  steps 5–6, 2026-12-17.)
- [ ] **G69.** `report_numbers.py REPORT LOG...`: the numbers of a report that none of the
  named logs holds, as `usage.py numbers` has it for guides. A gate was reported "at 88%
  shared load", which nothing had measured. (From the 12m storage series self-review,
  2026-12-24.)
- [ ] **G70.** `usage.py status --draft` checks a guide's shape (a whole `.cpp` first, a code
  block in each task) before its prose is written. (The same self-review.)
- [ ] **G71.** The release step says how the CHANGELOG line that keeps a guide must look: a
  line that begins with "Usage guide unchanged: ", as `UNCHANGED` in
  `tools/usage/usage_current.py` matches it. When the words stand in the middle of a line
  it names that line. The step failed for `random`, `random-linux` and `random-windows`
  with the right words in the wrong place. (From the 12l usage-formats self-review,
  2026-12-24.)
- [x] **G74.** `source_lint.py --prune` refuses while sources are untracked: it dropped
  entries that were still needed. So does `size_check.py --prune`, which had the same
  fault; with `--paths`, for the sources there. (From the 12m time self-review,
  2026-12-24.)
- [ ] **G72.** `usage.py sync` names a sentence that says what a line it inserts says ("In
  your own program", "The list below") when one stands beside it already. It inserted a
  second one three times. (From the 12l usage-formats self-review, 2026-12-24.)
- [ ] **G68.** `usage.py examples NAME`: formats a component's examples, builds them on both
  compilers and the board preset, writes their outputs, and prints a line for each and what
  changed. (From the 12m setup-again and the 12l usage-formats self-reviews, 2026-12-24:
  the next to build of the usage tools, each worker has a script of its own for it.)
- [ ] **G67.** `usage.py status` names the passages of a guide about functions that the
  branch changed since main, so that prose about a mended function is read again. (From the
  12l net-low self-review, 2026-12-24.)
- [ ] **G66.** A guide's frictions stand in one place, its "Where it stands", and no more in
  its 12m item too. The item keeps the link, the target example, what holds and the defects
  as checkboxes; `usage.py status` stops asking for them there, and `usage.py frictions
  [NAME]` prints them for whoever plans the API work. It changes `usage_plan.py`, the
  `usage-guide` skill and every 12m item: when no guide batch is open. (Decided by the PC
  lead, 2026-12-24; the alternative was to generate the second copy.)
- [ ] **G65.** `usage.py sync` names every block without a marker, not only the first. (From
  the usage-linux self-review, 2026-12-24.)
- [ ] **G5.** `rewrap.py` fixes:
  - [ ] `--fix` skips the released entries of a CHANGELOG (the executor-defects self-review,
    2026-12-24);
  - [ ] `--check` takes several files, and a mode refills every paragraph that it finds (the
    usage-linux self-review, 2026-12-24);
  - [ ] it keeps the one-line fields `check_release.py` reads (`Untrusted input:`,
    `Footprint gate:`) on their own lines (the Windows PC's NetVSC, VMBus, heap and shim
    self-reviews, 2026-12-22);
  - [ ] `--lines A-B` refills or checks only those lines (tools batch 5, 2026-12-15;
    the host HTTPS handshake's dashboard self-review, 2026-12-22: a whole-item rewrap
    made a one-line edit a 160-line reflow);
  - [ ] it keeps a new plan item's hanging indent (small-items sweep, 2026-12-18), and
    refills all of an item that starts with `- [ ]`: it took the first line alone, put
    its overflow at 6 spaces, and called an item whose fourth line held 105 characters
    "already wrapped" (tools batch 8, 2026-12-23);
  - [ ] it stops at a `// ---` divider line (12g (c) no-MMU region, 2026-12-17);
  - [ ] it keeps a "Built (" line as its own paragraph inside a list item
    (`default_pool` give-back, 2026-12-17);
  - [ ] it refuses a line inside a generated section (plan reorganization,
    2026-12-17);
  - [ ] it refills a tool docstring's indented usage paragraphs (build-target labels,
    2026-12-15);
  - [ ] it states the width it checked, rather than "already wrapped" for a list item
    with a 93-character line holding inline code (the host HTTPS handshake self-review,
    2026-12-21).
- [ ] **G6.** The C++ scanners read the tree right. `cxx` reads `extern "C" int f() {` as
  a linkage block and counts its lambdas as functions (three `LLVMFuzzerTestOneInput`
  bodies over the limit missed: netstack's `stack_input_fuzz` and `stack_input6_fuzz`,
  tcp's `connection_fuzz`), reads `libraries/storage/fat/tests/fat_test.cpp` from line
  83 to 1,319 as one function, misses a member with a trailing `requires` before its body
  (bcm2835 `gpio.hpp`'s `poll`) and members after some brace-initializing constructors
  (`examples/web-app/app.hpp`), and keys `TEST_CASE` names without their literal.
  `source_lint.py` reports findings after an unparenthesized `requires` clause instead of
  the clause, loses the access section after a member's trailing `requires`, reads a
  lambda in a struct's base list as a one-letter member, and reads a lambda with a
  trailing return type in a loop condition as an initializer list (`await-operand`, no
  test). Fix `cxx` first, then re-prune source_lint tree-wide and compare again; then
  `size_check.py` uses `cxx.Source` instead of its own scanner (over 1,494 sources on
  2026-12-14 size_check found 396 bodies `cxx` did not, `cxx` 126 the other did not, and
  4,786 shared bodies got different names); keep the comparison as
  tools/lint/scanner_diff.py. (From the 13h tools-batch-4 self-review, 2026-12-14; also
  13h split-tooling, 2026-12-14; GCC co_await, 2026-12-14; 12d web router, 2026-12-14;
  server-sent events and 12g metrics, 2026-12-17.)
- [ ] **G7.** `check_release.py`: the 15-line Verification limit enforced, and checked
  when a README is edited (a lint step), not first at the gate; a names-only mode that
  needs no build, reporting selected component counts and refusing an unmatched `--only`
  name (`--only https` passed selecting nothing, HTTPS being an example); its usage when
  run without a build directory; whitespace collapsed when matching a hazard title (a
  CHANGELOG wrapped at 90 characters splits it); one shared `Footprint gate:` line
  parser; the `config-valid` ratchet keyed by component and struct, not header path.
  (From the workers' self-reviews, 2026-12-13; also RP1 GPIO, 2026-12-13, and M5 CI
  scope, 2026-12-20; 13j E8 redesign-core, 2026-12-14; 12g https shared-pool,
  2026-12-16; 12g IPv6 coverage, 2026-12-16; io-prototype step 4 second, 2026-12-16;
  `default_pool` give-back, 2026-12-17.)
- [ ] **G8.** The release ratchet (521 held, 2026-12-13) shrinks: one pass fills the 90
  `Names:` lines; one reorders the time and media READMEs' headings (about 100); the
  test-file rule narrows to "no generic file name, the ctest target starts with the
  component" (about 15 held, not 138); `check_release.py --findings` prints the ratchet
  JSON and `--prune` drops only fixed entries, taking a path so it lowers only the
  entries a change touched (`source_lint.py --prune` is tree-wide; `size_check.py
  --prune --paths` exists). (From the workers' self-reviews, 2026-12-13; also exfat
  benign-sets, 2026-12-13; 13h storage-splits, 2026-12-14.) Count the backlog with
  `tools/lint/backlog.py`, not from these numbers.
- [ ] **G9.** `docs_check.py`: takes file paths (`--files F...`), to check only what a
  change touched; flags placeholder tokens (`TIDY_RESULT`) left in plan files; checks
  that `research/README.md`'s table stays sorted by path; checks backticked ctest names
  in `research/` (or `compliance.py cases` does); compares a tick's "(N cases)" with the
  test file's `TEST_CASE` count. (From the workers' self-reviews, 2026-12-13; also
  network-headers split, 2026-12-14; research tooling, 2026-12-13; test-suites research,
  2026-12-22: four names were wrong from memory; the host HTTPS handshake's L4
  self-review, 2026-12-22.)
- [ ] **G10.** `compliance.py check` reports, as `check_release.py` does, the names it
  cannot look up in an unconfigured build tree as unchecked, not as failures. (From the
  workers' self-reviews, 2026-12-13.)
- [ ] **G11.** `tools/release/bump.py` fails on an `## Unreleased (...)` heading instead
  of skipping it (it matches only a bare `## Unreleased`; four CHANGELOGs had one, made
  bare 2026-12-13). (From the workers' self-reviews, 2026-12-13.)
- [ ] **G12.** Over-aligned coroutine state: a lint refusing an `alignas` above 64, or a
  type that has one, as a coroutine's local or by-value parameter
  (`.claude/rules/drivers.md`, "Over-aligned objects"); and the over-aligned locals scan
  (each Clang unit to IR before optimization, locals aligned above 64 listed) as a tool,
  run by hand before a milestone (the request is `plan/adhoc/overaligned-frames.md`).
  (From the Windows PC's StorVSC, heap round 2 and over-aligned frames notes,
  2026-12-22.)
- [ ] **G13.** A lint pattern against `.error() ==` on a result that may hold a value
  (undefined; it hid a surviving mutant), with a tests rule pointing at `error_or(...)`.
  (From the RP1 endpoint self-review, 2026-12-13.)
- [ ] **G14.** `check_deps`'s refusal of a quoted include in `libraries/` says to move the
  header to `include/vtr/<name>/detail/`. (From the 13j E4b self-review, 2026-12-13.)
- [ ] **G15.** Registry queries: `registry.py --diff REV`, the components whose namespace
  regex changed, and the namespaces a component owns with the header that opened each (a
  forward declaration of `vtr::alloc` once made `http` own it). (From the 13h tool batch 3
  self-review, 2026-12-14; also http frames, 2026-12-13.)
- [ ] **G16.** A rename helper for `short-name` fixes, tools/lint/rename_short.py FILE OLD
  NEW: a one-letter name renamed within its scope. (From the uring IPv6 self-review,
  2026-12-15: 29 one-letter parameters copied from `net.hpp` renamed by hand; also tools
  batch 5, 2026-12-15: the I/O prototype's step 1 renamed by hand across 11 files.)
- [ ] **G17.** A read-only upkeep count report by revision, with explicit units for
  ratcheted files, individual findings, held components and proposed numbered decisions
  (the template excluded), taking ratchet paths and scan logs, keeping provenance and
  refusing unfamiliar field shapes; bounded shape and count queries in place of complete
  raw ratchet output; it modifies no ratchet and accepts no decision. (From the
  upkeep-after-cache self-review, 2026-12-19; also validation-batch,
  upkeep-after-diagnostics and upkeep-after-reasons audits, 2026-12-19; upkeep after
  TAP, 2026-12-21.)
- [ ] **G18.** An explicit aggregate-only API-comment coverage report, reusing
  `source_lint.py`'s component filter and all row, without printing every component or a
  magic nonmatching filter. (From the upkeep-after-cache self-review, 2026-12-19.)
- [ ] **G19.** The C++ expression helpers move from `source_lint.py` (1075 lines) into
  `cxx.py`. (From the GCC co_await self-review, 2026-12-14.)
- [ ] **G20.** The unused import `tools/lint/py_lint.py` will refuse when its file next
  changes: `json` in `tools/coverage/coverage.py` (the other one named, `os` in
  `tools/tests/test_check_gate.py`, is gone). (From tools batch 5, 2026-12-15.)

Done:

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
  - [ ] Seven more have the fault in directories other tasks held then:
    `tools/interop/fetch-hpack.sh`, `fetch-ordinary.sh`, `fetch-qifs.sh`, `h3spec.py` and
    `interop_runner.py` there, and `tools/hyperv/hv_hello.py` and `hv_traffic.py`.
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
  - [ ] Not yet known to have run on a real split (the tls and pci splits of 2026-12-22
    used `split_header.py`, which calls it).
- [x] `registry.py`'s `namespace_of` drops a testing header's namespace only when another
  component owns it (2026-12-14).
- [x] `tools/lint/rewrap.py FILE LINE`, `--check`, `--fix` (b0392471a);
  `--selftest-tree` (776cc6f4d) and `--selftest-tree --changed` in `ci.sh deps`
  (f521308d9).
- [ ] **G22.** A document's backticked `tool --option` is not checked: `docs_check.py`
  checks paths only, so the measure skill's claim that `collect.py` passes `--cpu K`
  through stood though `collect.py` takes no `--cpu`. Check each cited option of an
  in-tree tool against its `--help` or argparse table (a new `tools/check-deps/` check
  in deps). (From the PC tools lessons self-review, 2026-12-23.)
- [x] **G23.** `rewrap.py --check FILE` reports the paragraphs that the working tree
  changed and counts the others, which `--whole` lists: a worker editing a shared file
  tells its own lines from others'. (From the second PC lessons self-review, 2026-12-24.)
- [ ] **G31.** `usage.py citations NAME`: check, and renumber, a guide's `file.hpp:LINE`
  citations against the code (twelve renumbered by hand after a split). (Phase 11
  leftovers self-review, 2026-12-27.)
- [ ] **G30.** `rewrap.py` folded a CHANGELOG list item's continuation line "Usage guide
  unchanged: ..." into the item, though the release step reads it only at a line's start:
  keep that line's start inside a list item too, as it does for a paragraph. (From the
  12g leftovers 3 self-review, 2026-12-27.)
- [ ] **G24.** `rewrap.py FILE LINE` refills a Python docstring to 100 columns, not to
  the 90 its paragraph already keeps (twice in the tiers batch), and broke an E28
  paragraph mid-sentence ("refuses\n an"): keep a paragraph's existing width, and refuse
  a refill that splits a line inside a word pair it did not choose. (From the tiers
  self-review, 2026-12-24.)
- [ ] **G76.** New public identifiers are checked against the footprint gates'
  `--forbid` regexes of the programs that include them: `detail::no_body_reader` in a
  header tripped `hello_minimal_footprint_no_json`'s `body_reader` forbid, found only in
  a dependent build by the lead. Either `source_lint.py` reports a new identifier that
  contains a forbid term, or `check.py precheck` names the footprint gates of the
  components that include a changed header. (From the 12i batch 1 self-review,
  2026-12-28.)

- [ ] **G25.** `compliance.py summary --surveys [--rows WORD]` counts each status per
  survey and lists the row numbers; `compliance.py check` covers the surveys too (status
  words, cited names). (11 protocol surveys, 2026-12-24.)
- [ ] **G26.** `usage.py status NAME --draft` lists every template failure of a guide at
  once, not the first: five kinds cost five write-sync-rerun cycles. (12l usage6,
  2026-12-25.)
- [ ] **G27.** A prune for `tools/check-release/ratchet.json` that keeps the file's order,
  and `source_lint.py --prune` that does too: both were edited or reverted by hand. (12l
  usage6, 2026-12-25.)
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
- [ ] **H63.** `ab_headers.py REV PROGRAM.cpp`: a header library before and after a change, by
  its output, its object file, its compile time and its instructions. Five commands by hand
  for the theme engine's template. (From the 12o theme-studio-two self-review, 2026-12-24.)
  It also compares the printed lines of a sweep over the same inputs: how many differ, the
  largest differences, the time. And `precheck` compiles the changed `.cpp` files with
  Clang (`-fsyntax-only`): a gate of 12 minutes failed on a warning that GCC lacks. (From
  the 12o wide-themes self-review, 2026-12-25.)
- [x] **H62.** `insn.py` has a time limit, five minutes unless `--limit` says otherwise,
  and prints each benchmark as it is counted. At the limit it stops valgrind and names the
  case it was in, with a smaller `--iterations` or an `--exact` as the way on. Without a
  filter, `json_bench` ran 72 minutes and printed nothing: one case parses 64 KB, 10,000
  times. (From the 12l usage-formats self-review, 2026-12-24; tools batch 22, 2026-12-27.)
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

Done:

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
- [ ] **H17.** `lock.py run -- CMD` refuses at once, naming the tool, when CMD is one that
  takes the lock itself (`bench/collect.py`, `perf/ab.py`), instead of deadlocking; the
  measure skill says so, and a worker wrapped one anyway. (12g display, 2026-12-24.)

## I. Fuzz

- [ ] **I4.** `campaign.py --reach`: which seeds reach a named function (by coverage),
  so a worker can show its hand-written seeds hit the path they were written for. (From
  the QUIC and HTTP/3 batch's self-review, 2026-12-24.)

- [ ] **I3.** A tools/fuzz/seed.py that writes binary seeds, since Write cannot. (From
  the F6 findings' self-review, 2026-12-13.)
- [ ] **I64.** `campaign.py --merge` keeps the old corpus files where their coverage is the
  same: one merge took 499 files to 734 and showed 650 changed ones that nobody reads.
  (From the 12m hosts-table self-review, 2026-12-25.)
- [ ] **I61.** `campaign.py` prints how many corpus files its merge wrote, not their names.
- [ ] **I60.** A command that replays a fuzz corpus against another commit's headers and
  lists the inputs whose result differs, to show a fault on old code in one step. (The Pi
  worker, 2026-12-23.)

Done:

- [x] **I62.** `campaign.py` merges its finds into the committed corpus only with `--merge`;
  else they stay in the working corpus, and a line counts them (one run had left 1,409 files
  beside 7). An earlier run's reproducers stay in `previous/`, none in the place of another
  of its name, and a line names them. (The Windows PC's tools batch 12, 2026-12-25; from the
  12m time and kept-and-drive self-reviews.)
- [x] **I63.** `campaign.py` warns when a target ran under 100 inputs a second. (The Windows
  PC's tools batch 12, 2026-12-25; from the 12m audio self-review, part three.)
  - [ ] `audio_rate_fuzz` managed 1,887 inputs in 120 s: it should convert fewer frames for
    each.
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

- [ ] **J23.** `interop_runner.py`: keep a case's logs and capture when it times out, and
  a `--reference CLIENT SERVER` mode that runs a case between two peers, so a finding is
  checked against the runner before quic is blamed; and a per-packet decrypted summary of
  a case's capture (packet type, number, frames), instead of reading tshark by hand. (From
  the QUIC and HTTP/3 batch's self-review, 2026-12-24.)
- [ ] **J24.** `tools/boards.py check` is not run until deps: a change to a library an
  image links leaves its support page stale, found only after the merge. Run it from
  `commit_checks.py` when a component a board page lists changed. (From the QUIC and
  HTTP/3 batch's self-review, 2026-12-24.)

- [x] **J1.** `interop_runner.py --sweep`: every case's seconds and the total,
  refusing to start while old runner containers or networks exist. (From the QUIC/HTTP/3
  suites self-review, 2026-12-23.) Done 2026-12-23 with stand-ins for docker and the
  runner.
  - [ ] Not run: no sweep and no docker listing has run against a real Docker (the PC has
    none). Run `tools/interop/interop_runner.py --sweep` once on the Linux machine.
- [x] **J2.** One runner case list, `tools/interop/qns/runner_cases.txt`, read by CMake,
  `interop_runner.py` and the image's `run_endpoint.sh`. (From the QUIC/HTTP/3 suites
  self-review, 2026-12-23.) Done 2026-12-23; `run_endpoint.sh` ran outside its image,
  its paths moved and its servers stand-ins.
  - [ ] Not run: the image has not been built with the list in it, nor a case run on it
    (the PC has no Docker). `ctest -R quic_runner_quic_go_retry` covers both.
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
  - [ ] Not run: `tools/screenshots/screenshots.py` has taken no picture since the move
    (the PC has no headless Chromium shell); its unit tests pass. The next capture shows
    it.
- [x] **J7.** `--dns6-late` waits, 15 s at most, for dnsmasq's first RA, and the image is
  judged from there on, not from dnsmasq's start. (From the 12g https shared-pool and NTP
  loose-ends self-reviews, 2026-12-16.) Done 2026-12-23.
- [ ] **J8.** `qemu_run.py` stops as soon as every `--expect` matches, where the run does
  not also need the guest to go quiet (a 13 s boot took 32 s of wall time). (From the web
  minimal-API research self-review, 2026-12-13.)
- [ ] **J9.** A shared helper in `qemu_run.py` that kills a guest still holding a test's
  forwarded port, for every QEMU test that can leak one. (From the 12d run-command
  self-review, 2026-12-14.)
- [ ] **J10.** `qemu_run.Guest` dumps the QEMU monitor state before killing a guest on
  timeout (opt-in by an environment variable). (From the load-failures self-review,
  2026-12-13.)
- [ ] **J11.** `qemu_run.py` options: `--firmware` (choose the firmware build),
  `--silent-timeout S` (fail when the image prints nothing within S seconds of the
  firmware handing over), `--print-defaults` (each architecture's default memory and CPU
  count; the tables design took three greps to find `-m 256`); and `screen_text.py
  --crop`. (From the 12g display self-review, 2026-12-15; also 12g page-heap chunks,
  2026-12-16; tools batch 5, 2026-12-15.)
- [ ] **J12.** QEMU introspection: an inspect mode of `qemu_run.py` that runs `info
  qtree`, `info mtree` and `info registers` on a machine, and tools/qemu/qemu_caps.py over
  QMP, a device's options and a CPU model's properties for the pinned build (`-cpu
  host,help` prints no `hv-*` properties, so the research worker grepped QEMU's source).
  (From the three research self-reviews, 2026-12-13.)
- [ ] **J13.** tools/lab/host_caps.py: which kernel modules, device nodes and test peers
  (hostapd, btvirt, `mac80211_hwsim`, `/dev/vhci`) this machine has. (From the three
  research self-reviews, 2026-12-13.)
- [ ] **J14.** `check.py pycheck FILE`: import a lab test script and compile its regexes
  without booting QEMU. (From the link-local loose-ends self-review, 2026-12-16: a first
  QEMU run died in 0.3 s on a Python error.)
- [ ] **J15.** `hello_web_qemu` creates `VTR_SAVE_SCREEN_DIR` when it is missing (the
  save is in `tools/test-runner/qemu_run.py`; the test script is held). (From the RTC
  time-quality self-review, 2026-12-16.)
- [ ] **J16.** A bounded prerequisite report taking a declared interpreter and peer list:
  the selected executable paths, versions, import origins and required capabilities
  (with B23); add it when another provisioning task repeats the inspection. (From the
  ordinary interoperability peers self-review, 2026-12-19.)
- [ ] **J17.** When extending the hashed-wheel installer, a tiny offline wheel fixture
  proving artifact rejection independently of host packages and network access. (From
  the ordinary interoperability peers self-review, 2026-12-19.)
- [ ] **J18.** A bounded package extraction evidence helper taking an image digest,
  package names and an output directory: package versions, extraction paths and loader
  dependencies under the caller's UID, container evidence apart from the host's packages;
  a peer-startup mode taking the effective UID and executable, recording exit status and
  bounded logs without installing host services. (From the cold-prerequisite
  self-review, 2026-12-19; also nginx startup.)
- [ ] **J19.** An inventory of the tests that run an external suite or peer. (From the
  test-suites research self-review, 2026-12-22.)
- [ ] **J20.** `--no-ping` in hello-web's IPv6 labs too (`hello_lab.py`'s
  `dnsmasq_options`), once `libraries/net/ntp` recovers from a first request without a
  reply: as that repair's regression test, and 3 s a boot. The repair is on the PC's
  branch `speed` (1ba966e79, pushed as 8e7a2554a); netstack's half, a link-local source
  address while the global one is tentative, is open and the Linux lead's. Until then the
  ping stays: with `--no-ping`, 5 of 8 boots had no time 30 s after the routes. DHCPv6's
  DNS server was known before the SLAAC address was usable, so NTP's first request left
  from the link-local address and got no reply; a source needed all four of its first
  burst, and the next poll was 64 s later. (From tools batch 8, 2026-12-23.)
- [ ] **J21.** `--no-ping` as `netns.Dnsmasq`'s default, for the other labs that boot an
  image or a host by DHCP (the web app's `m1_test.py` first): dnsmasq holds every offer
  3 s to ping the address. Run each test five times after it: an earlier lease can
  uncover a race, as in J20. (From tools batch 8, 2026-12-23.)
- [x] **J61.** The scripts of `examples/` (https, sntp-tool, storage-demo, web-app) and
  `tools/test-runner/qemu_run.py` take their directory from `tools/netns/run_dir.py` too, so
  that a killed run's goes. The two of sntp-tool and the web app's `m1_test.py` and
  `interop_test.py` had left theirs after every run (21 `/tmp/vtr-m1-tls-*` on the PC, 13
  `vtr-sntp-dns-*`), those of https after a run that raised. (From the Windows PC's tools
  batch 11, 2026-12-23; batch 12.)
  - [ ] `libraries/net/quic/tests/interop_test.py` and
    `libraries/security/tls/tests/interop_test.py` still use `mkdtemp`: both components are
    claimed by the Linux lead (`plan/claims.md`, 2026-12-24). They delete it at their end,
    not after a run that raises or is killed. The change is three lines, as in
    `examples/https/interop_test.py`.
- [ ] **J63.** A runner for a closing list of checks: a line for each with its status, and an
  exit status that is the worst of them. Workers write one each time, and two reported a
  failed gate as "exit code 0", the status of an `echo`. (From the usage-cpus self-review,
  2026-12-24.)
- [ ] **J65.** `tools/hyperv/hv_run.py --repeat N`: N boots, a line for each and a count of
  empty consoles. Ten boots are what shows a cure, and each worker wrote the loop by hand.
  (From the vmbus-again self-review, 2026-12-24.)
- [ ] **J64.** The guides' demo images take one file for each guide, with one function, from
  a list in CMake. `guides_demo.cpp` holds the code of six guides in one `app_main`, whose
  order matters; one that hangs hides the others, and every batch conflicts there. (From
  the usage-cpus self-review, 2026-12-24.)
- [x] **J62.** `usage.py numbers [NAME...]` lists each number with a unit in a `USAGE.md`'s
  text that neither a tested example's output nor the component's README holds, and
  `usage.py check` says how many there are, which is no failure. Sceptical readers had
  found such numbers in five guides (`telemetry`, `random`, `arena`, `gpsdo`, `dns`). (From
  the 12l batch 1 self-review, 2026-12-24; the Windows PC's tools batch 12.)
  - [ ] It is not quiet enough to fail on: 218 numbers in 51 guides on 2026-12-24, many of
    them fair (an example's input, a voltage from a data sheet). Nobody has read the list
    through yet. What would tell an input from a claim is open.

Done:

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

- [ ] **J25.** `tools/qemu/repeat.py TEST -n N -p PRESET`: run a registered test's command N
  times, one line per run and the pass count (hand-written twice in one batch). (12g hwnet,
  2026-12-24.) With `--rev REV`, the same against a clean build of REV, to tell a flake
  the branch brought from one main had (built by hand for h3spec: 12g defects,
  2026-12-25).
- [ ] **J26.** `quic_hq` traces each refusal (its slots' states and the records held):
  `--trace` samples every 20 ms, too coarse for h3spec's 0.2 s run, and a temporary
  `fprintf` found the cause. (12g defects, 2026-12-25.)
- [ ] **J27.** A keep-console mode for passing QEMU script tests (a passing run's console
  is not kept, so "0 drops" was read from a log that held none), its ring-drop and
  sink-drop lines counted apart; and `tools/qemu/bisect.py TEST GOOD BAD` over a
  registered QEMU test (a bisect of `hello_web_qemu` was run by hand). (12g j display,
  2026-12-26.)
- [ ] **J28.** An event-log lookup that names which outputs (console, `/log`, display)
  show a given record kind, and how many console lines a request makes; with a
  display-only record kind in `vtr/log`, so a mark meant for the panel never needs a
  console filter. (12g j observe, 2026-12-26.) The feed to `/log` carries an aside marker
  too, so log.js filters by the flag, not by matching words. (12g j extras, 2026-12-26.)
- [ ] **J29.** `check.py gate --base REV`: names which failures the merge base has too, so
  main's failing tests are told from the branch's at once; and `commit_checks.py` reminds
  of an image's kvm-x86_64 test list when a commit changes code the image links. (12g j
  extras, 2026-12-26: three failures, all main's, found only at the closing gate.) Again in
  12g T3 (2026-12-27): three of main's failures cost 10 to 30 minutes each to place. Also
  wanted: a finder for the tests and outputs that print a type's size (`sizeof`, frame
  bytes), and a check of every reader of `CMakePresets.json` for the first-parent-only
  reading of `inherits` that `tools/cmake_tests.py` had.

## K. README image and screenshots

- [ ] **K20.** `tools/readme_image.py measure` without `--build` read a stale kvm-x86_64
  tree and rewrote the showcase with an older image's sizes (function names 80 KB, not 62):
  build first by default, or refuse when the image is older than its sources. (The lead,
  2026-12-27.)
- [ ] **K19.** `tools/display_layout.py WxH --lanes N [--code]`: the zones' rows, the
  waterfall's height and the code's corner from `detail::place_zones`'s numbers, so a brief
  that moves something on the display is checked against each screen size in seconds. The
  QR code's fit on 800x600 was found by hand. And `run_page.py`'s diff prints a changed
  line whole: its 200-character cut hid the expected text. (12g j8, 2026-12-26.) Also
  `display_layout.py widths`: each preset's screen width and every row width band
  (narrow, short start, full) it falls in, so a layout change sees its side effects
  (1024-wide hosts' stacked rows changed unseen); and `screen_text`'s `zones_text`
  printing each row's start, which took a boot to see. (12g hosts, 2026-12-27.)

- [ ] **K14.** `tools/screenshots/frames.py GIF [--max live|bars]`: each frame's live
  lines, each lane's bars per sub-row and its "+N", or the best frame, through
  `screen_text`; a flat trial retake was committed before anyone counted its bars. (12g
  display, 2026-12-24.)
- [ ] **K15.** `screenshots.py` checks the GIF's size cap against the trial's bytes per
  frame before the committed capture, or lengthens `--interval` to fit, instead of
  refusing after it: a capture at 0.33 s was lost at 1,011,442 bytes. (alog4, 2026-12-25.)
- [ ] **K16.** `screen_text.py --gif FILE --frames LIST` reads frames of a committed GIF,
  and `--expect FILE --diff` compares a frame with expected text. (alog4, 2026-12-25.)
- [ ] **K17.** `readme_image.py sources --write` rewrites the showcase's source blocks;
  `measure` without `--build` read a stale build in the main tree at a merge and gave a
  109 KB drift (see K61). (alog4, 2026-12-25.)
- [ ] **K18.** `screenshots.py --resample FRAMESDIR` rebuilds the GIF from kept frames at
  new intervals without a boot, printing bytes and frames; the tool removes its
  `/tmp/vtr-shots-*` directory unless `--keep-frames` (one was 908 MB, 31 were left);
  `screen_text.py --redact-lan` with `live_net.py`'s ranges; a recorder that keeps the GIF
  under its cap whatever the run's length. (12g live-net, 2026-12-25.)

- [ ] **K61.** `readme_image.py measure --check` without `--build` refuses an image older
  than HEAD, or says its age: one six hours old gave a drift that no commit had. (From the
  usage-cpus self-review, 2026-12-24.)
- [ ] **K60.** `readme_image.py measure --check` says which part of a drift the merge base
  has already: of 4,560 bytes, 48 were the branch's. (From the protocol-list self-review,
  2026-12-24.)
- [ ] **K13.** `screenshots.py --audit DIR`: list a capture's warning and error lines (by
  the event log's colours or prefixes) before it is committed; and refuse for a missing
  aioquic only when the run's traffic has HTTP/3 steps. (From the 12g dashboard
  self-review, 2026-12-24.)
  - [x] The aioquic refusal: `screenshots.py`'s `http3_interpreter` looks for aioquic's
    Python only when the traffic has an HTTP/3 step and refuses then without one
    (`test_screenshots.py`'s `AioquicTest`, 3 mutations killed).
  - [ ] `--audit DIR` is not written. It reads the GIF's frames too, not only the console:
    W or E rows, and a frame off the text grid's palette (a firmware picture). (From the
    12g close-(i) self-review, 2026-12-24.)

- [ ] **K1.** `readme_image.py resolve`: settle a merge conflict in its generated blocks
  only (take either side, then `measure --build`, and stage), as `plan.py resolve` does
  for `PLAN.md`. (From the frame-classes self-review, 2026-12-16; also tools batch 5,
  2026-12-15: a whole-file `--theirs` on the showcase dropped a hand-written line; 12g
  (i4) and 0114 step 2, 2026-12-17.)
- [ ] **K2.** `readme_image.py measure --diff` and `--check` tell the branch's own drift
  (to rewrite with `measure`) from drift already on main. (From the 12g (e) TCP leases
  self-review, 2026-12-17; also 11b unfinished-status, 2026-12-21.)
- [ ] **K3.** `readme_image.py measure --build --write` rewrites the numbers and checks
  them in one command. (From the 12g https shared-pool and NTP loose-ends self-reviews,
  2026-12-16.)
- [ ] **K4.** `readme_image.py measure` warns when the "other" row grows. (From the
  web::h3 batch self-review, 2026-12-22.)
- [ ] **K5.** Code instantiated in the application's own object (about 9 KB of templates
  in `hello.cpp`'s object: std:: algorithms, formatting; 1.6 KB from web-host's
  `host.cpp`) placed by the symbol's namespace rather than left in Other; an object with
  no library to name needs a rule by symbol. (From tools batch 4, 2026-12-15; also the
  hello-web README item, 2026-12-15.)
- [ ] **K6.** A read-only `readme_image.py embedded-file` comparison taking an EFI path,
  an expected source file and optional payload delimiters: the source's bytes and digest,
  an exact embedded match, an identified older payload's bytes and first difference; it
  fails without an exact match. (From the error-page keepalive self-review, 2026-12-19:
  it would have found the stale ARM dashboard before its failed boot.)
- [ ] **K7.** `readme_image.py sources` names both differing lines. (From the live log
  self-review, 2026-12-18.)
- [ ] **K8.** A check that hello-web's README line count matches `hello.cpp`. (From the
  12g dashboard self-review, 2026-12-17.)
- [ ] **K9.** Rename `tools/readme_image.py` to a name for what it now checks (the
  showcase), in an upkeep pass. (From the showcase self-review,
  2026-12-16.)
- [ ] **K10.** `tools/screenshots/screenshots.py --keep DIR`: keep a run's logs and
  screendumps. (From the 12g screenshots self-review, 2026-12-15.)
- [ ] **K11.** A stand-in test of `screenshots.py`'s whole run, so a route change that
  breaks its traffic fails a test. (From the dashboard screenshot self-review,
  2026-12-18.)
- [ ] **K12.** `screenshots.py --dashboard-only --hold S` boots the image and keeps it up
  for probing. (From the dashboard screenshot self-review, 2026-12-18.)
- [ ] **K13.** A per-frame report of a GIF trial (bytes a frame, what changed in it) with
  the budget projected, so a held page's cost is known before a second trial; and
  `make_site_test --docs DIR` over a trial's frames, with `make_site.py` reading the lane
  count and the QR corner from the console's `display:` line instead of copies. (12g j
  extras, 2026-12-26: five GIF trials, a reader fixed after the locked retake.)
- [ ] **K14.** A theme-recipe trial script: each recipe's least differences under the
  four visions and its contrasts, without a probe per guess. (12g j extras, 2026-12-26.)

Done:

- [x] The root README's hello-web section kept current (the owner, 2026-12-15):
  `readme_image.py sources` in `ci.sh deps`, `measure [--build] [--check]`, the map
  `tools/readme_image_parts.json`, and names placed through the link map.
  - [x] Obsolete: "the README's block is not remeasured here": it has been remeasured
    since (9e220a1b4 among others).
- [x] The appended `.vtrn` name table and the rest of the file as rows (d4629d1d3), the
  headers and alignment row bounded, and `layout` (689aae650).

## L. Sessions, logs and waits

- [ ] **L1.** A retained test-log summary taking preset and test names, or an artifact ZIP
  and testcase: provenance (the run and revision), assertion totals, skips, batch counts
  and time, the largest individual case, named-case status and time, bounded failure
  output and selected counters, from complete logs without rerunning; batch and individual
  timings apart; mutation batches with A15's per-entry provenance; captured before log
  rotation, never inferring totals from the remaining failure files. A
  tools/perf/ctest_times.py that sums and compares ctest logs is part of it. (From the
  ordinary interoperability peers self-review, 2026-12-19; also host HTTPS diagnostics,
  reason and native TLS record-adapter, 2026-12-19; F6/F10, 2026-12-13.)
- [ ] **L2.** `tools/sessions/stats.py --by-day`, and a count of rule-file loads, for 13h
  E2's "after" numbers. (From the workers' self-reviews, 2026-12-13.)
- [ ] **L3.** `tools/wait.py`: a log waiter that knows each tool's summary line (mutate,
  gate, test) and returns when it appears. (From the 12g (a) JSON self-review,
  2026-12-15.)
- [ ] **L4.** A script that searches session transcripts and saved logs for a console
  around a pattern. (From the console cut self-review, 2026-12-18.)

Done:

- [x] `tools/tests/test_wait.py` no longer flaky under load (2026-12-14).
- [x] `tools/wait.py` documents its cap, prints the resume command and exits 3
  (fa2b5e7b6; asked by the RP1 SPI and I²C self-review, 2026-12-13).
- [x] Obsolete: "`wait.py --cap` defaults to the timeout" (the workers' self-reviews,
  2026-12-13): the 100 s cap is deliberate, under the Bash tool's 120 s limit, and
  `--cap 0` waits the whole `--timeout`.
- [ ] **L5.** Filing a self-review's section 7 means grepping by hand whether each text
  is already in its target: a `lessons.py pending [SELF-REVIEW...]` that prints, per
  proposed text, the file and line where it is filed or "absent". (From the PC tools
  lessons self-review, 2026-12-23.)

## M. CMake helpers, test labels and cmake_tests.py

- [ ] **M1.** Every test names what `check.py test` builds: the tests the ratchet holds
  labelled (`tools/lint/backlog.py unlabelled-tests`: footprint gates, the web app's Linux
  and interop scripts, ntp's interop, tcp's differential) and
  `tools/check-deps/unlabelled-tests.json` emptied, by a `vtr_footprint_check` CMake
  helper that labels its test, footprint-gate tests carrying `build-target:` labels; and
  the label check moved into `tools/check-deps/`. (From the request bodies stream
  self-review, 2026-12-15; also build-target labels, 2026-12-15; 12g display,
  2026-12-15.)
- [ ] **M2.** A `vtr_compile_fail` helper in `cmake/vtr.cmake` that gives a
  must-not-compile test its build-target label, its include directories and its DEPS, so
  `*_refused` include lists are not written by hand (`hello_web_events_refused`'s
  response file is the pattern). (From the 12g log self-review, 2026-12-15: the
  unlabelled `log_refused_*` made `check.py test` build 838 steps; also charconv,
  2026-12-15.)
- [ ] **M3.** `cmake/vtr.cmake`'s functions refuse arguments they cannot place, and a
  target without `SOURCES`. (From the Windows PC's StorVSC, heap round 2 and over-aligned
  frames notes, 2026-12-22.)
- [ ] **M4.** A build directory notices a changed toolchain file in every path, not only
  `check.py`'s (which reconfigures since 586fd51c4): `cmake/vtr.cmake` records a hash of
  the toolchain file and fails configure, naming `--fresh`, when it differs. (From the RP1
  endpoint worker, 2026-12-13: after 13j E2 changed the freestanding toolchains, about 20
  `*_unwind_tables` tests failed in a stale tree.)
- [ ] **M5.** `cmake_tests` supports loop control or refuses unsupported semantic
  commands explicitly: its silent `continue()` omission added 28 nonexistent hosted checks
  on each freestanding profile. Compare discovered registration against configured hosted
  and freestanding profiles. (From the M5 TAP/holes self-review, 2026-12-20.)
- [ ] **M6.** `tools/cmake_tests.py` reads `string(LENGTH)`, or `mutate.py` names what it
  cannot read. (From the 12g dashboard self-review, 2026-12-17.)
- [ ] **M7.** `tools/cmake_tests.py --diff REV`: the ctest names a CMake change added or
  removed. (From the 12d Intel NICs self-review, 2026-12-14.)
- [ ] **M8.** A test that `compliance.py` and `cmake_tests.py` read the same set of ctest
  names (compliance missed tests in `.cmake` files). (From the 12d web-app router
  self-review, 2026-12-14.)
- [ ] **M9.** `check.py lister TEST`: the deps lister compared with ctest for one test,
  without a gate, and `.claude/rules/cmake.md` listing the CMake variables the lister
  understands (the lead's file). (From the http frames self-review, 2026-12-13.)
- [ ] **M10.** Each toolchain file sets a `VTR_ALLOC_MAX_CPUS` CMake variable, so the
  cxxabi-state gate stops parsing `CMAKE_CXX_FLAGS`. (From the 13j E6 self-review,
  2026-12-14.)
- [ ] **M12.** `cmake_tests.py`'s stale-tree check (`ctest_stale`) reads only timestamps,
  so a preset configured with an option value other than its preset's (linux-clang with
  `VTR_ASYNC_FRAMES=OFF` where the preset says ON) compares as current and `ci.sh deps`
  fails on the tests the preset adds (`coro_off_*`). Compare the cached option values with
  the preset's and name the one that differs. (From the live-waits self-review,
  2026-12-28.)

Done:

- [x] **M11.** `cmake_tests.py` sets `CMAKE_CROSSCOMPILING` as CMake does, when the
  toolchain file names the system. Without it the reading of linux-aarch64 had 44 tests
  that ctest does not (`coro_frames`, the ngtcp2 runs), and `ci.sh deps` and every gate
  failed in a worktree where that preset is configured. (2026-12-23;
  `tools/tests/test_cmake_tests.py`, `tools/tests/cmake_tests_mutations.json`.) (From the
  Windows PC's 12k worker, 2026-12-23.)
  - [ ] The comparison with ctest still covers only the presets that are configured in the
    tree: a preset nobody has configured can disagree unseen. All eleven agreed on
    2026-12-23.
- [x] `cmake_tests.py` names the missing and duplicate tests when counts differ, and keeps
  empty list items as CMake does (2026-12-14).
  - [ ] `web_refused_expect`'s item 0 (`"compiles"`, a workaround) may now be `""`, with
    its comment.
- [x] `build-target:` labels on the interop and script tests, `build-nothing`, and
  `tools/tests/build_target_labels.py linux-gcc --check` in `ci.sh deps` (bbaeaa933).
- [ ] **M60.** A test with `REFUSES_NTH` compiles the sources of every library below it
  into itself, so weak definitions meet strong ones: `throw-trace`'s `uncaught.cpp`
  replaces `coro`'s `escaped_detached`, and on Windows `web`'s `error_page.cpp` does not
  link. `libraries/net/web-server/CMakeLists.txt` filters both out by hand for
  `web_server_memory_test`. Wanted: `_vtr_refuses_nth` in `cmake/vtr.cmake` leaves such
  sources in their libraries. (From the Windows PC's `web::serve` worker, 2026-12-26.)

## N. Other tools

- [ ] **N179.** `footprint.py table PLATFORM --check` says when a README's size table is
  not that of the programs built, and `campaign.py` prints the machine's load with its
  inputs a second: a fuzz target that gave 216 inputs in 60 s gave 11,323 in 20 s on
  another day, and nothing said why. (From the self-review of typing to a Pico 2,
  2026-12-28.)
- [ ] **N180.** Two findings of a worker about the gate (2026-12-28).
  - [x] The lint step keeps to `CMAKE_BUILD_PARALLEL_LEVEL`: it ran one clang-tidy for
    each processor, 32 here beside a limit of 3. `VTR_TIDY_JOBS` still wins. With a limit
    of 3 a long lint takes longer, and `precheck` reads fewer sources in its 20 s and
    names the others. (Tools batch 28, 2026-12-28.)
  - [x] `check.py warm` says under each preset how many of its build steps were of other
    components, whose, and why. Most of what a worker saw was a fault: ninja's
    `vtr/NAME/all` holds the tests, benchmarks and examples of every component that CMake
    first met below NAME (`vtr/network/all` has `vtr/net-linux/all`), and the first build
    of a gate built them all. It builds the component's own now. (Tools batch 28.)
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
  - [ ] No run yet on a finished feature of a library: the first ones show whether the
    time is enough for a header that many include.
  - [x] `check.py lint` without files, on a clean tree with commits ahead of main, lints
    what the branch changed, and says so. (The same self-review.)
  - [ ] A chain of checks in one job stops when one of them is killed: after a gate that
    the lead had stopped, the next one started. (From the damaged cards' self-review,
    2026-12-28.)
  - [ ] After five to ten features, `done.jsonl` is read once: which ran over, what was
    left out, and whether a later run found something there. (From the self-review of
    `check.py done`, 2026-12-28.)
- [ ] **N183.** `merge.py check` skips the tool tests that a commit passed on the same
  files: they are 110 to 125 s of its two minutes, also for a merge of text. (From the
  self-review of `check.py done`, 2026-12-28.)
- [x] **N176.** The gate's step `users` runs the lists that are cheap (23 tests, 16 s) and
  prints the others shortest first, each with its price. Its first full runs took 228 s in
  four gates and found nothing; a line of what it had not run named the test that failed
  an hour later, and nobody read it. (N176 to N178: from the self-review of a vault and
  the passwords of users, 2026-12-28.) `tools/users_run.py`: 150 s of likely time for all
  lists together, ended after 240 s. A fault planted in `net-windows` that only
  `web_server_system_test` shows failed the gate, whose last line names the test; the 23
  tests took 26 s there with their build. (Tools batch 28, 2026-12-28.)
  - [ ] A list on a preset that is not configured here has no price, so it is named and
    not run: the images' presets in a worktree that never built one.
  - [ ] A program that may ask a name server is run only when it stands in the list of
    those that were read (`ASK_NOBODY`): a new one is named and not run.
- [ ] **N177.** `check.py test` and the gate say when a test's time on linux-gcc, times
  what the standalone build takes for others, is over its limit: `crypto_vault_runs` took
  14 s there and ran out of 60 s in the closing gate.
  - [x] A `[note]` of both names such tests, with their time and limit
    (`tools/standalone_late.py`; tools batch 28, 2026-12-28). The factor, 5, is measured
    over the 728 tests with recorded times: it names 17 of them, one of the two that ran
    out of their time, and 13 that never took half of it. A test whose own time in a
    standalone build is recorded in a checkout here is judged by that.
  - [ ] The other of the two is not named: `dwc2_root_watch_test` took 18.5 s of 120 on
    linux-gcc, and over 6 times as long there. A factor of 7 names both, and 35 others.
    Claude's reading, with its author's: give the two a smaller size or a `TIMEOUT`; if
    the note has named nothing useful by the next upkeep pass, take it out.
- [ ] **N178.** `tools/usage` lists the `co_await`s of a guide's example, each with the
  names that are read before it and used after it. The verdict is a person's.
- [x] **N175.** `check.py test NAME --stack 256K` runs a test's program with a small
  stack, which shows tasks that nest at `-O0` and `-Og`, and `usage.py output NAME_runs`
  writes the `.out` file of a test by its name, where `usage.py refresh` takes a whole
  component: edits by hand lost a space. (From the self-review of a thousand bad days for
  a drive, 2026-12-28; tools batch 28, 2026-12-28.)
  - [ ] `drive_bad_days_exfat_test` on linux-gcc ends with SIGSEGV at 256K and passes at
    512K; on linux-clang it passes at 256K. What nests there is not looked at (`drive`'s).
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
  - [x] The gate of a component whose public header changed compiles its users on
    linux-gcc and runs nothing (`tools/header_users.py`, a syntax check of two minutes at
    most, whose time `--price` counts from the number of users): `net-linux` leaked the
    name `vtr::secrets` into each network program, and 820 `.cpp` files say `using
    namespace vtr;`. Those that a new namespace can harm come first. (Tools batch 27,
    2026-12-28.)
  - [ ] All users of a header that most of the tree includes: 2036 sources use `core`'s,
    at about 3 seconds of one job each. The step counts what it left out and names the
    command; the last line builds them.
  - [x] It says which `vtr` headers and namespaces a public header newly brings.
  - [x] `mutate.py` names the case that skips in an oracle and proposes a `filter`, before
    it compiles the mutants (tools batch 27, 2026-12-28).
  - [x] 41 entries that had been run from a list in the scratchpad counted as "never ran"
    at the gate: a `CMakeLists.txt` was edited while they ran, so no proof was kept, and
    ten later runs pushed the file of their verdicts out. Such a run is kept now, and
    counted in a note (tools batch 27, 2026-12-28).
  - [x] `check.py test NAME -p A,B` runs two presets at a time (`tools/preset_runs.py`;
    tools batch 28, 2026-12-28). They share the jobs of one, so a test with a
    `RESOURCE_LOCK`, or labelled `quiet`, runs alone over both, builds included: a planted
    pair never met in 50 rounds, while ordinary tests did. An edited `fat_torn_test` on
    linux-gcc and linux-clang took 32 s and not 63 (3 jobs, load about 12).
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
  - [x] Looked for once by hand, with a pass over the optimized code
    (`find_lost_values.cpp` there): 1244 of windows-clang's 1250 translation units, in 14
    minutes. One function has it, `take_back` in
    `hal/windows/audio-effect-windows/src/install_steps.cpp`: `last_`, the step last
    announced, was lost when a part threw and then `progress` threw too. It keeps nothing
    across a `try` any more, and the pass finds nothing there.
  - [ ] The other 6 did not compile alone: three tests of `crypto` that were renamed
    meanwhile, and `audio_effect_windows_night_install.cpp`, `tls`' `interop_peer.cpp` and
    `contour_dll.cpp`, whose generated files were not built.
  - [ ] The pass in a build of windows-clang, as a check: `catch_on_stack.cpp` in
    `cmake/toolchains/` is loaded there already.
  - [ ] A contract test with the report's `example.cpp` that fails when a new Clang gets
    it right, so that nobody goes on looking for it.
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
- [ ] **N165.** From the self-review of tools batch 25 (2026-12-27). At a load above 20
  `check.py precheck` takes 86 to 127 s, and that is when it is used.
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
  - [ ] `tools/more_seeds.py` counts how often the loop is reached, and proposes a number
    of seeds: `fat_crash_test.cpp`'s takes 5 s a seed, since it is run once for each cut.
  - [x] `mutate.py --check-spec` prints stale entries whole, the first 20 of a run, and
    `check.py lint` shows 60 lines of that, not 15. (Tools batch 26, 2026-12-28.)
- [ ] **N164.** What tools batch 25 found beside its items (2026-12-27).
  - [x] Five unused imports went, from `examples/web-app/tests/soak_test.py`,
    `hardware/gpsdo-hat/design/sheet_ocxo.py` and
    `libraries/media/color/tests/reference.py`, which `py_lint.py` reads only when they
    change, and the lines over 100 characters with them. (Tools batch 26, 2026-12-28.)
  - [x] `hal/barrier/tests/asm_check.py` looks for headers with `rglob`, which follows no
    link. (Tools batch 26, 2026-12-28.)
  - [ ] GCC 14 ends with an internal error on a copy of
    `libraries/io/simulation/tests/contracts_test.cpp` that has a `#line` with the
    source's name before its first line, and compiles the copy without it, so
    `tools/more_seeds.py` writes none.
- [ ] **N163.** From the self-review of a test that finds its seed (2026-12-27).
  - [x] A `check.py gate` whose tests passed counts the branch's mutation entries that
    were killed at older code alone, and prints the command for exactly these. An entry
    run by a command counts as old after any change of the tree, which the line says.
    (Tools batch 25, 2026-12-27.)
  - [ ] `tools/traces.py --base REV`: builds the simulated tests at REV and here, runs
    both with `VTR_TRACE_OUT`, and prints "N worlds in M programs, K programs differ",
    each with how many of its worlds. A program that differs from itself from one start to
    the next is named as that. It was a scratch script of 40 lines and 18 minutes with 8
    jobs; it is the proof for any change to the simulator, the executor or a clock.
    - [ ] First the simulator has to write its traces: no commit has `VTR_TRACE_OUT`,
      which was in the scratch copy alone (looked for on 2026-12-28, tools batch 26). A
      REV from before it is built with the change on top, or refused with that sentence;
      `tools/build_at.py` builds a past revision's binaries as they are.
  - [x] `tools/more_seeds.py FILE:LINE --seeds 300` runs a test's loop over seeds in a
    changed copy, each seed in a process of its own, and lists the seeds that fail with
    the first line of each. By hand it took three tries: a loop without braces, a build
    that failed and old programs that ran in its place. It takes 96 of the tree's 99 such
    loops; the other three count in another way. (Tools batch 25, 2026-12-27.)
  - [x] `check.py gate testing`, and `precheck`, say what tests a tool of that name: its
    tests, on windows-clang too, the tool tests of its name, and `affected-tests` of its
    headers. (Tools batch 25, 2026-12-27.)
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
- [ ] **N64.** The text of a PDF, by page, for research from primary sources: nothing on the
  PC reads one, and a worker wrote 120 lines to throw away. (From the blue-edge self-review,
  2026-12-24.)
- [ ] **N63.** Who switches over an enumeration: from a type to the files that name its
  values, with those marked that `plan/claims.md` gives to somebody else. A new enumerator
  held up a finished merge, since it forced a line in two claimed files.
- [x] **N62.** `probe.py` names the library that holds an undefined symbol, as `--link`
  wants it. (From the 12m setup-again self-review, 2026-12-24.)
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
  - [x] `mutate.py --since REV --list` names the reasons for which each entry was selected,
    with the changed file (`because: function, helper (lib/a/tests/a_test.cpp)`), and
    `--reason entry,function,case` selects by them: the rule "those whose code or killing
    test changed" is a command now. Asked for again by the self-review of Contour's loud
    level. (Tools batch 20, 2026-12-27.)
  - [x] `campaign.py` answers "too few inputs" as its result, not "clean", after a run
    that tried 77: under 1,000 beside its seeds, or under 10 a second. (The same.)
  - [x] `probe.py --like TARGET -p PRESET` compiles and links a scratch source as an
    existing program of that preset is: on windows-clang a probe of
    `vtr/net/system_network.hpp` finds Linux's header first.
  - [x] `check.py precheck` notes a changed library that images link when no footprint diff
    was made since (`tools/footprint_due.py`; a diff of an image without it does not count).
  - [x] `source_lint.py`: a `co_return;` that ends an `if constexpr` block without an
    `else`, in front of another await. Closed without a check, as Clang does not keep a
    frame for each: a coroutine of that form takes 1,120 bytes with the `else` and without
    it, at `-O1`, `-Og`, `-Os` and `-O2` (linux-clang). GCC keeps the locals of the part
    that is never reached (608 bytes for 88, of which 500 are one array). In the tree nine
    blocks end so before an await; in seven the `co_return` is under an `if` of its own,
    and an `else` would be wrong. The other two are in `dns`' `resolver_impl.hpp`
    (`resolve`, with an order) and `drive`'s `open_impl.hpp` (`Other`).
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
  - [x] `tools/registry.py`: a type of another component declared ahead (`namespace vtr::exec
    { class open_scope; }` in `hyperv`'s `guest.hpp`) does not make its namespace the
    component's own: it broke `virtio_footprint` on three compilers. (The lead,
    2026-12-27.)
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
  - [x] After a crash of the machine, `tools/half_written.py [--delete]` finds what a
    build left half written: objects, archives and programs that are empty, begin with
    zeros or have lost their end. `ninja` took a `clipboard_day` of 18 MB of zeros for
    built. The compiler cache is left out: ccache makes a broken result anew by itself.
  - [x] `check.py gate` prices the tests of a component that never ran on a preset from
    its tests on other presets of the sort, else from the middle one of all components of
    all checkouts: from the one component timed here it refused three times for 8 min 56 s
    that were 16 s.
  - [x] `check.py test` shows the last output of a script test that timed out: a script's
    print was held back in its buffer, and lost when ctest ended it.
  - [x] `merge.py builds` says which worktrees' build folders can go, since their
    self-review is merged, and deletes them by name; `check.py` warns under 40 GB of free
    space. 91 worktrees held 187 GB, and the disk ran full.
  - [x] No tool's search of the tree follows a link: `py_lint.py` refuses an added
    `recursive=True` and `followlinks=True` (`glob` with `**` follows, `pathlib` does not;
    `tools/` had one more, over QEMU's directory). A link in `build/scratch` to its own
    worktree kept `gate.py`'s `cmake_dep_names` busy for 80 minutes in a commit (that one
    is repaired with the batch "a disk in one line").
  - [x] `commit_checks.py`, and `merge.py check` with it, ends a tool test that takes ten
    times its usual time, and names it with what it was doing (`tools/tool_tests.py`;
    nobody was told for those 80 minutes).
  - [ ] `ci.sh deps` runs `tools/ci/unit_tests.py` without that limit.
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
- [ ] **N150.** From the self-review of what a search of the network costs an image
  (2026-12-27).
  - [x] `footprint.py diff OLD NEW --symbols --part NAME=REGEX` says what one saved image
    costs over another, by parts. The comparison of two files was there already; the parts
    were four scratch scripts.
  - [x] `footprint.py repeats IMAGE`: symbols grouped by their name without template
    arguments, with count, sum and largest.
  - [x] `rewrap.py` (tools batch 22 did this) leaves "Usage guide unchanged:" at the start
    of its line, where the release check looks for it.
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
- [ ] **N148.** From the self-review of a drive's smaller erase (2026-12-27).
  - [x] `size_table.py COMPONENT --alike` names the rows of `sizes.json` whose code
    differs by less than 1 % though the programs do different things: one of them links
    the other's steps. By hand it was 42 KB in an image that calls `erase_whole_disk()`.
    Over both tables of the tree it names one pair, `drive`'s `append()` with all letters
    and with `ascii_letters`, 576 bytes apart: a choice, not another call's steps.
  - [ ] An `any_drive` links about 29 KB of another call's steps (105,272 and 105,288
    bytes by hand). No `sizes.json` has it, so `--alike` cannot show it: its rows first.
  - [x] `check.py precheck` says that it ran no clang-tidy, and what does (tools batch
    22).
  - [x] `frames.py budget` refuses a key that ends in `-async` already.
- [ ] **N147.** A build folder that exists follows its preset. When a preset gains or changes
  a cache variable, ninja's regeneration keeps the old value, and `check.py` and `ci.sh`
  build and pass in a configuration that `main` does not have: `VTR_ASYNC_FRAMES` stayed
  OFF in `linux-gcc`, `linux-clang` and `linux-asan` of three worktrees (2026-12-27).
  - [x] `check.py`'s `ensure_configured` compares what the preset gives, inherited and
    included values too, with `CMakeCache.txt` (`tools/preset_cache.py`, 2 ms a call), and
    configures again where they differ, with a line that names each variable. A variable
    that the preset no longer gives goes; one that no preset names stays. Two processes
    never configure one folder at once. `build`, `test`, `gate`, `precheck`, `warm`,
    `lint`'s clang-tidy, `insn.py`, `probe.py`, `size_table.py`, `footprint.py`,
    `frames.py try`, `readme_image.py --build` and `mutate.py` go through it.
    (`tools/tests/test_preset_cache.py`; tools batch 22, 2026-12-27.)
  - [ ] `ci.sh` and `tools/ci/run.py` (the Linux lead's) do not. A stage that builds runs
    `cmake --preset` each time and is right. What takes a folder as it is: `run.py`'s
    tidy stage (`if configured(preset)`: `--target build.ninja` alone), and `ci.sh`'s
    `[ -f build/... ] || cmake --preset` in the release, compliance and tidy stages. Each
    can ask `check.ensure_configured(preset)`; `run.py` imports `check` there already.
  - [ ] What only reads a build folder says nothing of an old one: `check.py list`,
    `includers`, `affected-tests`, `sweep.py --alone` and `commit_checks.py`'s compile of
    new mutants. Each builds nothing and passes no test.
- [x] **N146.** `check_release.py` compares the titles of the hazards in a README with its
  CHANGELOG below 0.4.0 too, once that has a "- Known hazards:" item (70 of 176
  components). It found 9 titles of 6 components that the CHANGELOG lacked, one of them
  renamed (`arena`), and from 0.4.0 on 3 more, whose titles take two lines and were never
  looked at (`uring`, `executor`): all are named now. An old title that a CHANGELOG still
  has is not reported: entries keep what was true at their release. (Self-review of
  `service_browser`, 2026-12-27.)
- [ ] **N145.** From the self-review of tools batch 21 (2026-12-27).
  - [x] `commit_checks.py --commit FILE --amend [PATH...]` makes the last commit again:
    its own subject is no longer refused, all that it then holds is checked, and one that
    `origin/main` has is refused.
  - [ ] It runs the tests of the direct importers of a changed Python tool too, or names
    them when they are many (`check.py`, `gate.py`): splitting `probe.py` broke
    `call_cost.py`, which only `ci.sh deps --full` told. The selection is
    `tools/ci/unit_tests.py --of`, the Linux lead's.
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
- [ ] **N131.** `careless.py` says in its last line when it tried nothing, and
  `check.py test` names what a test left in the temporary directory. (Self-review of 12m's
  desktop libraries, 2026-12-26.)
  - [x] `careless.py`: "nothing was tried", and why, in place of "0 bad".
  - [x] `check.py test`: each test gets a temporary directory of its own (`tools/test_tmp.py`,
    TMPDIR, on Windows TMP and TEMP), and a `[note]` names what it left there. A failed
    test's stays until the next run. All tests of `ioring`, `net-windows`, `net-linux`, `wav`
    and `web-server` left nothing; the folders in Windows' own were `vtr-browser-*`, of page
    tests that were stopped, and one of an old `net_windows_secret_file_test`.
  - [ ] The gate, whose tests of a preset are one run of ctest, and `test --repeat` do not
    look.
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
- [x] **N121.** `tools/repeat.py TEST_FILE [N]`: one test file eight at a time for N rounds,
  each kind of failure once with its count: how a test that fails 4 times of 200 is found
  and proven repaired. `tools/repeat.py N -- COMMAND` too, with the spread of the times and
  the log of the slowest run and of each failure. (Self-review of tools batch 16; 12m
  careless-gate, 2026-12-26; tools batch 17.)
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
- [x] **N129.** `merge.py tests` runs, and the gate names, the tests of a component whose
  script, page or CMake file names a changed file of another (`tools/named_files.py`):
  hello-web's pictures were retaken, `website_hello_test` reads their rows, and nothing
  had named it. `merge.py tests` also runs the page tests, which only wasm has and no
  merge ran. And a preset in which no changed component has a test is no failure of
  `merge.py tests --run` when the others ran. (The PC's lead, 2026-12-26; tools batch 17.)
  - [ ] A name that a script puts together from parts, as `DOCS + 'README.md'`, is not
        found.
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
  - [x] [fat](../libraries/storage/fat/README.md)'s table: all five of its rows differed, the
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
  - [x] It runs the tests that a test's fixtures require and builds what is missing (five
        whole runs did not try `wav_meter`, whose input another test writes); it ends with
        one list of all that was not tried, each with its reason; it does not run programs
        that a mutation run left in `build/`. `--all` runs every example once, where a
        search of the sources chose before: that had left out those that read their input
        by `scanf` or name their words other than `argv`, with 19 bad runs among them.
  - [x] `check.py gate` runs it over the changed examples of a library or driver, for 50 s
        a component after they are built (the step `careless`). A new bad line fails the
        gate; a known one does not, and what no time was left for is named.
  - [ ] Not tried by any run, as no command line of theirs succeeds in the cage: 35 of 586
        examples, most of them the network's, which want a peer. A cage with a peer in it
        is a larger work.
  - [x] It prints the seconds of each part when a run is more than 10 s over its limit,
        and takes results as they come, so that a slow example hides no bad line behind
        it: the same 9 s over `fat,exfat,dns,web-client`, which showed 3 of 24 examples,
        now show 6 and 8. The limit kills its processes, where `Pool.terminate()` waits
        for them without a bound. (12m careless-gate, 2026-12-26; tools batch 18.)
  - [ ] Why one run limited to 9 s took 61 s is still not known: the same command took 13
        s in four runs of the old tool, and 13 and 15 s in two of the new one.
- [ ] **N117.** What a removed worktree's gates and mutations took stays known:
  `build/gate/times.json` and mutate's times go with the worktree, so no checkout here has
  a time of a gate of `netstack` or `quic`, the longest ones, and `tools/gate_price.py`
  prices them from other components. (Tools batch 16, 2026-12-26.)
- [x] **N118.** `commit_checks.py` says a failure when it has one: a line of 120
  characters, found in 0.9 s, was told after the 65 s of the tool tests. (Tools batch 16.)
  Each check is told as it ends, and ten seconds after the first failure those that still
  run are ended and named, since who waits for the command sees nothing before its end;
  `-k` waits for all, as `merge.py check` does. The same line is now told in 0.3 s, and
  the command ends after 10.6 s. (Tools batch 18.)
- [ ] **N119.** `ci.sh deps` took 2 min 35 s of the 3 min 28 s of a warm gate of `arena`,
  and 3 min 40 s of a cold one, since `tools/` had changed: the stages that a change of a
  tool needs run side by side, or fewer. (`tools/ci/`; tools batch 16, 2026-12-26.)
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
  - [ ] A cold gate that is priced under 20 minutes can take longer and is not stopped, as
        that of `fat`: one other checkout had timed its steps (linux-asan 230 s, here 600
        s). The price goes by the load and the jobs since N122, but does not know what
        ccache holds.
  - [ ] The build of `--dependents` is priced as if ccache held nothing: 4 minutes for
        `fat`'s users, which took 22 s with their tests.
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
  - [ ] A header of the lowest libraries is behind thousands (`lease.hpp`: 6,390, of which
        251 were reached): it says so and exits 3; `--yes` takes them all, in hours.
  - [ ] A header that no unit of the entry's preset has been built with here is
        `not known`: the include graph could name a unit that includes it.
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
  - [ ] Not repaired, as others work there: `tls_first` (`tls-stream`) ends with an
        uncaught exception for a directory; `uring_disk` returns 0 after
        `failed: I/O failure`; `http_fetch`, `quic_hq` and `whos_there`, and of the
        drives' `fat_card` and `partition_file`, return 0 when their output cannot be
        written; `fat_first` and `exfat_first` return 0 on a full disk; `grid_first`
        (`text-grid`) leaves half a picture there and does not say so. `contour_listen`
        (`contour`) takes `4,5` and `4x` for 4, writes over a song that is called
        `contour.wav.part`, and fails without a word when the band's file cannot be
        written.
  - [x] An example that is not built is built first (N110).
  - [ ] Not tried: a path inside a word (`--in=FILE`), a directory as an input, files that
        an example finds below its directory, and two runs at once.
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
- [x] **N95.** `check.py gate contour-windows` finds the component's four tests on
  windows-clang: `tests/windows` builds it in `vtr/contour-windows`, where a gate looks, and
  no longer in a directory of its own, which gave "unknown target 'vtr/contour-windows/all'".
  `test_cmake_tests.py` refuses an application that is built elsewhere. (Contour's refit,
  2026-12-26.)
- [ ] **N94.** `hello_qemu_test.py`, when a line is missing on the console, prints the nearest
  lines and every "dropped N records"; and `screenshots.py` prints the room left under the
  recording's size limit, with a warning under 10 %. (From the self-review of the
  recording, 2026-12-26.)
- [ ] **N140.** `tools/browser/look.py`: `type=` also sends `change`, as a hand that lets
  go does (its pictures of the studio show Undo disabled after a change, which a reader
  took for a fault); a `click=` whose selector finds nothing fails; and a tall page is cut
  into columns that fit one picture. (From the site on a telephone, 2026-12-27.)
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
- [ ] **N92.** `ci.sh outer` ends at `linux-gcc-dependents` with "the changed components' own
  tests have not all passed at this tree" for a test that no stage of the run selects:
  `linux-gcc-changed` starts from a newer commit than the dependents do, so a component
  changed between the two is not tested again when its record is stale. The changed stage
  should take those tests in. The tier run in another checkout gets past it. (The PC's
  lead, a round that failed twice with no failing test, 2026-12-25.)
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
- [x] **N86.** `merge.py tests` for a component whose name is in many tests (`web` on
  kvm-x86_64: 64) keeps the component's own as `tools/own_tests.py` has them, an image's
  test that the root `CMakeLists.txt` registers among them (`web_match_qemu`), and
  `--run` on a preset without any test fails: that is no pass. (The PC's lead, the
  router's merge, 2026-12-25; tools batch 15, 2026-12-26.)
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
- [x] **N81.** `winvm.py ask SCRIPT.ps1` runs a script in the machine and prints its
  answer, `run --again PART` does one part of the experiment again, and `run --only PART`
  does it alone; the loud bass without an effect is a step of it. (From the self-review of
  13d's Windows experiment, 2026-12-25; built with the installer.)
- [ ] **N80.** `tools/known_skips.json` has a group for skips that a preset's emulator
  causes on any machine (qemu's user mode: three entries stand under this PC's name).
  (From the self-review of tools batch 14, 2026-12-25.)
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

Done:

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

## O. Not tool work: rules, skills, briefs and code filed here

For the lead: these are not tool changes, so the Windows PC's tool batches leave them.
Each keeps its source; a rule, skill or agent file is the lead's to edit.

Rules, skills, agent files and briefs:

- [ ] Code: http3's stop and idle bound each choose when to close; one closing measure
  shared by both. And a GOAWAY's watermark for a client that skips stream IDs. (Phase 11
  leftovers self-review, 2026-12-27.)
- [ ] Code: throw-trace's `block()` in `src/lines.cpp` and `rows()` in `src/names.cpp` walk
  a block of seven-bit numbers the same way; one helper in `detail/numbers.hpp` would serve
  both. (From the 12g leftovers 3 self-review, 2026-12-27.)

- [ ] For the owner (hooks are theirs): `commit_checks.py` refuses a merge commit as well
  as `git add` and plain commits while a mutant is staged; a worker's merge during a
  `mutate.py` run went through. (12g j8, 2026-12-26.)

- [ ] Fan-out prompts give each parallel worker its own anchor line in a shared plan file
  (four 13h A2 merges conflicted at one line). (The workers' self-reviews, 2026-12-13.)
- [ ] After 13h C3 to C15: each rule's state (enforced, ratcheted, advice) is a tag on
  its line in its home file, `.claude/README.md`'s inventory is generated from the tags,
  then CLAUDE.md drops its "Checked:" notes, toward about 120 lines. (The 13h C1/C2
  self-review, 2026-12-13.)
- [ ] `add-board` says a board README has the `Names: images ...` line. (The workers'
  self-reviews, 2026-12-13.)
- [ ] The vtr-worker file says to run emulated cross-preset build-tests first or alone on
  a shared machine (aarch64's `m1_uefi_idle` timed out at load 20); `tests.md` gives the
  `(void)name` advice its own bullet. (12d host-options, 2026-12-14.)
- [ ] The decisions rule says a citation from outside a record's Governs line extends the
  line in the same commit; a brief asking for sizes names the measure. (12d Intel NICs,
  2026-12-14.)
- [ ] `tests.md` says a parser's mutation entries are written with its tests, one per
  condition. (13h tool batch 3, 2026-12-14.)
- [ ] The vtr-worker file says to take a size baseline before editing anything. (12d
  web-app router, 2026-12-14.)
- [ ] `tests.md` names `--check-spec` for a Python tool's spec; the vtr-worker file says
  GCC's bugzilla refuses automated clients. (GCC co_await, 2026-12-14.)
- [ ] The decision-record rule says an amendment's items sit under a `## Decision` heading
  for `decisions.py` to number them. (12d URI fixes, 2026-12-14.)
- [ ] The virtio transport, virtio-net and PCI device constructors say their arguments
  must outlive them (`headers.md`; it cost three UEFI boots); `tests.md`'s "Shared
  helpers" names where a fake goes when it needs dependencies the component may not have
  (`simulation`, as `sim_network`); a header moved between components is followed at once
  by `check_deps.py` and the footprint tests. (12d hello-web, 2026-12-14.)
- [ ] `tests.md`'s volatile-function-pointer advice narrowed to `noexcept` and terminate
  paths; the vtr-worker file says to configure every build-test preset in the background
  at the start (an unconfigured preset cost 156 s). (13j Block devices, 2026-12-14.)
- [ ] A note in the footprint rule that sanitizer builds link their own `operator new`
  and static initializers, so a hosted gate forbids only the component's own symbols.
  (12d web router, 2026-12-14.)
- [ ] `errors.md` or `tests.md`: a lease-released check in a handler holds the lease in an
  object outside the `try`. (13j E8 redesign-core, 2026-12-14.)
- [ ] The new-library skill builds `-k` after a change to a widely included core header,
  before the gate. (12d URI and arenas, 2026-12-14.)
- [ ] The `measure` skill's busy-machine fallback (once at the current load, both sides
  alternated, provisional, a rerun item); `code.md`: an elided callee lives as long as
  its caller, so size frame pools from spawned roots; briefs that fence off a component
  say what to do when a change there is unavoidable. (13j E7 elision, 2026-12-14.)
- [ ] The merge-worker skill says a brief that sets a check's criterion cites the probe it
  came from, and names which gates have numeric baselines. (13j E6, 2026-12-14.)
- [ ] The new-library skill boots a one-throw (or one-call) smoke image before host tests
  around a hand-built input format; a tests rule gives a check that only matters on
  32-bit a 32-bit oracle where one exists. (13j E4, 2026-12-13.)
- [ ] A constant that rests on another OS's driver behaviour carries `// unverified:
  <source>`, hal/rp1's clocks and block constants first; a fuzz seed generator lives in
  its component's `fuzz/`. (RP1 endpoint, 2026-12-13.)
- [ ] A tests rule: a bound's test states the number, not the constant. (13j E2/E3,
  2026-12-13.)
- [ ] Specifications are cited from their verbatim text: a rule in `.claude/rules/` for
  protocols and file formats, and a kept copy with its provenance under research/.
  (exfat benign-sets, 2026-12-13.)
- [ ] Briefs name the gates already failing on main. (F6 findings, 2026-12-13.)
- [ ] `.claude/agents/vtr-worker.md` says why mutate and builds refuse to share a
  checkout, to find callers with grep and not a tree build, and to run `check.py lint`
  before a gate. (Caller-arenas, 2026-12-13.)
- [ ] The vtr-worker file: code moved to a new file must pass `source_lint`; build only
  the targets a measurement needs. (F6/F10, 2026-12-13.)
- [ ] A reproduction stop rule in the vtr-worker file (about 30 runs under the failing
  condition plus one harsher, then record the non-reproduction and add diagnostics);
  `qemu_run.output_file()` listed in `.claude/rules/tests.md`'s shared helpers.
  (Load-failures, 2026-12-13.)
- [ ] `research/FORMAT.md` says how a `file:line` a sub-agent read is checked before it
  is cited, and how to cite a web source read through a subagent; split
  research/web-minimal-api.md (design, prior art, measurements). (Web minimal-API
  research, 2026-12-13; exception-traces research, 2026-12-14.)
- [ ] The vtr-worker brief: measure what an opted-out program pays while choosing a
  design, not after it lands. (12d error-handler, 2026-12-14.)
- [ ] The lead's brief: a fix to what a check sees lands before work that prunes against
  it, and a scanner fix re-prunes tree-wide. (13h tools-batch-4, 2026-12-14.)
- [ ] The vtr-worker first-build step runs `check_release.py` for the component. (12d
  throw-capture, 2026-12-14.)
- [ ] The `merge-worker` skill's post-merge checks name `mutate.py --since HEAD^1
  --quiet`; the worker brief builds the first unit on linux-gcc and linux-clang together.
  (12g NTP pool, 2026-12-15.)
- [ ] The owner's call: `tools/hooks/no_shell_edits.py` judging an inline script's write
  target rather than its use of `open`, letting a write into the scratchpad through, a
  `$VAR` naming the scratchpad resolved, and a warning on a redirect into the
  scratchpad's root. Loosening the guard needs the owner's approval. (Plan reorganization,
  2026-12-14: 4,200 verified lines went through Write by four helper agents, about 400k
  tokens; also 13j E8 Streams and E7 elision, 2026-12-14; mutate-lock tools, 2026-12-15.)

Code:

- [ ] 13h D9: one deadline on the oldest send, re-armed at each completion, in place of
  a timer per slot (about 1 to 1.5 KB per lan95xx device for 16 slots); measure
  `sizeof(device)` before and after for both drivers. (The workers' self-reviews,
  2026-12-13.)
- [ ] `platforms/web-host/uefi`'s `uefi.hpp` templates move into `uefi_run.hpp` when the
  next item adds to it. (12d Intel NICs, 2026-12-14.)
- [ ] The 15 `await-operand` backlog sites rewritten (none changes its result under GCC).
  (GCC co_await, 2026-12-14.)
- [ ] `hal/arm/tests/mutations.json`'s three failing entries: the `pl011.hpp` "transmit
  interrupt masked" mutant does not build (write `(void)more;`), and the two
  `hal/aarch64/src/machine.cpp` QEMU entries survive, needing an oracle that sees the
  interrupt and a check that `--cmd` rebuilds the image from the mutated file; a
  deterministic test for a send a requested cancel cuts short (uring's `cancel_asked`).
  (13j E8 Streams, 2026-12-14.)
- [ ] One shared test helper recording a thrown code (`settle`, in async-io's
  `testing/thrown.hpp`; the catch-and-record pattern is in six test files, about 60 lines
  in four). (13j Block devices and E8 Streams, 2026-12-14.)
- [ ] One `vtr::alloc::detail` namespace only (a second clashed with `pool.hpp`'s inline
  one). (12d URI and arenas, 2026-12-14.)
- [ ] `benchmarks/compare/http-parser`'s recorded numbers were taken with exceptions off;
  the next run records them with exceptions on. (13j E8 boundary, 2026-12-14.)
- [ ] `designware_i2s_test.cpp` (774 lines) split. (RP1 PWM, I²S and ADC, 2026-12-14.)
- [ ] An upkeep pass renames the project accessors named `value()` (gpio, bcm2835, rp1,
  the gpio sim, buffer, sync) and empties the `value-call` backlog in
  `tools/lint/ratchet.json`. (13j E4, 2026-12-13.)
- [ ] Remove the parameter aliases in `hal/rp1/include/vtr/rp1/detail/chip.hpp` kept only
  for stable `from` text. (RP1 endpoint, 2026-12-13.)
- [ ] A `repair_report::misplaced_removed` counter in exfat, and one `classify()` for its
  scan, with exfat's D3. (exfat benign-sets, 2026-12-13.)
- [ ] `libraries/platform/acpi/fuzz/tables_fuzz.cpp` copies its input into a heap buffer
  of exactly the input's size; the fat and exfat checkers' `marked()` and `mark()` are
  safe for any cluster number. (F6 findings, 2026-12-13.)
- [ ] http2's frame-by-frame test peer moves into its `tests/harness.hpp`. (Caller-arenas,
  2026-12-13.)
- [ ] The six per-target `-O2` overrides: `sync_rings_test`'s goes after one ASan and TSan
  check; the five GPSDO and clock tests get scenarios that fit about 20 s at `-Og`, with
  the long versions labelled `long`. (F6/F10, 2026-12-13.)
- [ ] The web tests' run-loop fixture, copied four times, is extracted. (12d
  error-handler, 2026-12-14.)
- [ ] hello-web's twin prints the response page when a page check fails. (13j T4
  interposition, 2026-12-14.)
- [ ] One `bridge_receive` helper for the web-app twin's board bridges when a fourth board
  arrives, and the forked accept test on `in_bounded_child`. (13j E8 sweep, 2026-12-14.)
- [ ] When multicore images use `log`: the drain's 50 ms `remote_poll` becomes a
  cross-core wake (decision 0093). (12g log, 2026-12-15.)
- [ ] `%.*s` precision in the hal console formatter, or tests/freestanding/README.md names
  what it supports; a small shared framebuffer-view header so `uefi` stops depending on
  `text-grid`; a test that `screen_text.py`'s palette copy matches `pixel.hpp`'s table.
  (12g display, 2026-12-15; charconv CCV fixes, 2026-12-15.)
- [ ] Move `examples/hello-web/sim/ntp_servers.hpp` to `ntp/testing/` before a second twin
  uses it; rename `web::format_status` to `format_time_status`; a test that replaced
  sources show newest first. (12g NTP pool, 2026-12-15.)
- [ ] A note on `sim_network::run_until` that it does not advance time to its limit when
  no event is due, or a `run_for` helper. (12g event-log wiring, 2026-12-15.)
- [ ] One device-tree read-and-parse helper in aarch64-uefi shared by `efi_main` and
  `rtc_seconds`. (12g NTP offset and RTC, 2026-12-15.)
- [ ] `https_server`'s four template parameters become one policy struct at its next
  change; base64 and hex writers move to core if a third user appears. (12g
  every-version, 2026-12-15.)
- [ ] A threaded test for the log ring's negative-gap clamp; `ntp::pool`'s `replaced()`
  ring becomes a view of its hold table. (12g review-fixes, 2026-12-15.)
- [ ] An address-change hook in the IPv6 stack, so `native_ipv6` stops polling every
  second; one resolver path per image; the QEMU test's line checks order-independent
  where order is not the claim. (12g (e) IPv6 and mDNS, 2026-12-15.)
- [ ] `h2_interop_test.py` gains a load case of several HTTP/2 connections with one
  uploading, to kill `examples/https`'s surviving spare-buffer mutant. (12g https
  shared-pool, 2026-12-16.)
- [ ] A symbol-budget gate on `hello_web_events` (the event log with no RTC). (RTC
  time-quality, 2026-12-16.)
- [ ] The web serve loop that `web_serve_test` and `hello_web_memory` both carry, in a
  testing header of `web`. (Showcase, 2026-12-16.)
- [ ] Per-kind slot payloads in `uring`'s ring (11b's "slot payloads per operation kind",
  measured first), and a comment in `raising` that a derived policy's `finish` is found by
  name lookup. (Uring IPv6, 2026-12-15.)
- [ ] Tests pinning HTTP/1.1's Content-Type-before-Server order, and that a wrapping
  handler forwards `prepared_heads`. (Prepared heads, 2026-12-15.)
- [ ] The image carries the ELF's `.rela.dyn` (18.5 KB of hello_web.efi's `.rdata`) beside
  the PE `.reloc`: drop it from the loaded segment if nothing reads it at run time. (12g
  names and async frames, 2026-12-15.)
- [ ] An http2 benchmark case that takes long frames in pieces. (12g h2 pool,
  2026-12-15.)
- [ ] An out-of-line `std::uint64_t` `charconv::format_integer` for writers with many call
  sites (inlined at thirty calls it cost hello_web 5.7 KB). (Charconv, 2026-12-15.)
- [ ] The Linux host warns once when `never_blocking` falls back to a blocking write. (12g
  host review fixes, 2026-12-15.)
- [ ] An integer-only json footprint consumer with a symbol check that no decimal code
  links. (12d json, 2026-12-15.)
- [ ] The twin's DHCP metrics case copies `dhcp::client_stats`'s member names in a local
  struct: a test that fails off the UEFI build when a name changes. (12g DHCP and mDNS
  metrics, 2026-12-17.)
- [ ] Split HTTP/2's deadline cases (about 240 lines) out of `http2_streaming_test.cpp`,
  which has 42 cases, into `http2_deadline_test.cpp`. The http2 README's Verification
  names the interop tests (`http2_interop`, `http2_stream_interop`) next to the gate. (11
  HTTP/2 deadline, 2026-12-24.)
