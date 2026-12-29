# Tools: G. Docs, release and source checks

## G. Docs, release and source checks

*14 done: [in full](../done/tools.md).*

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

- [x] G1. The tools under tools/ that start with #! are executable (43 files were mode 100644... (done: plan/done/tools.md)
  - [ ] Seven more have the fault in directories other tasks held then:
    `tools/interop/fetch-hpack.sh`, `fetch-ordinary.sh`, `fetch-qifs.sh`, `h3spec.py` and
    `interop_runner.py` there, and `tools/hyperv/hv_hello.py` and `hv_traffic.py`.
- [x] tools/lint/move_entries.py --from OLD --to NEW [NEW...] (5fda31a02, 7e342825f); it answers the... (done: plan/done/tools.md)
  - [ ] Not yet known to have run on a real split (the tls and pci splits of 2026-12-22
    used `split_header.py`, which calls it).
- [ ] **G22.** A document's backticked `tool --option` is not checked: `docs_check.py`
  checks paths only, so the measure skill's claim that `collect.py` passes `--cpu K`
  through stood though `collect.py` takes no `--cpu`. Check each cited option of an
  in-tree tool against its `--help` or argparse table (a new `tools/check-deps/` check
  in deps). (From the PC tools lessons self-review, 2026-12-23.)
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
