# Tools: A. mutate.py and mutation specs

## A. mutate.py and mutation specs

*66 done: [in full](../done/tools.md).*

- [x] **A78.** An entry that main has too and that only moved to another file with the
  same text needs no run (`tools/mutate/unproven.py`; 2027-01-01). One that the branch
  itself added and then moved still does. Beside it `tools/lint/moved_py.py OLD NEW...`:
  what a split of a Python file lost, added, doubled or changed, one line each.
- [ ] **A79.** `mutate.py --build-only OUT` keeps a mutant's program, to try the old
  behavior by hand against a real peer. (https defect self-review, 2027-01-01.)
- [ ] **A77.** `mutate.py` keeps the output of a failed baseline. (12r servers
  self-review, 2026-12-29.)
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
  - [x] A sample of five specs (e1000, fat, uri, http3, web-app; 242 entries): (done: plan/done/tools.md)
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

- [x] A44. The compile pass compiles a header mutant through every unit of the entry's test that... (done: plan/done/tools.md)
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
- [ ] **A50.** `mutate.py --estimate --since BASE` run at a batch's start, so the closing
  selection's cost is known before the work, and a selection by the functions on an
  oracle's path rather than its included files: web-host headers every twin includes made
  most of hello-web's spec count as affected (3.7 to 23.6 h). (12g j display,
  2026-12-26.)
- [ ] **A52.** `mutate.py --indices --match TEXT`: the indices of a spec's entries whose
  quoted line or oracle holds TEXT, to rerun those a split moved. (Phase 11 leftovers
  self-review, 2026-12-27.)
