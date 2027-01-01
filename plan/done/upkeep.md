# Upkeep: what is done

Moved word for word from [the open file](../upkeep.md).

## Navigability (review 2026-12-11)

- [x] A `.ignore` that excludes `**/fuzz/*corpus*/` and `build/`, so that corpus entries
      (9,590 of about 11,100 tracked files) leave searches and globs (finding 2). Done
      2026-12-11: `rg -l Content-Length` finds 44 files instead of 97, and `rg --files`
      lists 1,496. Git and the fuzz tools don't read `.ignore`.
- [x] `tools/check.py list` without a configure. Print components, headers and test
      cases from the source tree at once, and take test names from the `CMakeLists.txt`
      files or a cached list. Configure only to build or run. In a fresh worktree, `list
      tcp` took 180.6 s, all of it configure (finding 3). Also measure `git cow add`'s two
      minutes and shorten them if the cause is ours. Done 2026-12-11: `list` never
      configures; without a tree configured here it reads the names from the CMake files
      (`tools/cmake_tests.py`, which runs `cmake/vtr.cmake`'s own functions with the
      preset's variables). The names and their order equal ctest's in all nine presets
      configured (`--self-test`, in `ci.sh deps`), and `list` printed the same lines as
      before for tcp, "zero window", http, uring, retransmit, sack and everything. In a
      fresh worktree `list tcp` took 7.3 s at load 65, against 109.8 s (107.5 s of
      configure) at load 50. `git cow add` (the external `~/.cargo/bin/git-cow`, not in
      this repository) took 45 to 90 s here: its time goes to reflink-copying files one
      by one, the 9,589 fuzz corpus files (9 to 22 s) and the extra checkout's `build/`
      (90,000 files, 11 GB apparent: 39 s, of which `build/standalone` 12 s and
      `build/fuzz-campaigns` 9 s), and to `git update-index --refresh` re-hashing every
      copied file (5 to 15 s; 0.2 s with `core.checkStat=minimal`). Nothing tracked
      causes it, so nothing was changed; pruning stale build output in the main checkout
      and `git config core.checkStat minimal` are the owner's to choose.
- [x] A size rule in `plan/rules.md`: lint warns on a source file over 1,000 lines, a test
      file over 1,500, and a function over 150. Exceptions are recorded in a list, so the
      outliers stop growing (finding 1). Done 2026-12-11: `tools/size/size_check.py`
      (a brace-matching scan, no compile database, about 2 s of CPU for the tree), run by
      `lint` on the files it lints as `[warn]` lines, never a failure;
      `tools/size/exceptions.json` holds 29 outliers (18 files, 11 functions), so lint is
      quiet today.
- [x] Shorter always-loaded documents (finding 7):
  - move per-target toolchain detail (Cortex-M, RV32, the arm64 kernel boards, the
    namespace lab) out of `CLAUDE.md` into a `toolchains` skill or
    `design/toolchains.md`, leaving a pointer;
  - cut `PLAN.md` status rows back to one short sentence, with the detail in
    `plan/history.md`;
  - add an index to `plan/reviews/` with each report's open-finding count.

  Done 2026-12-11: `design/toolchains.md` holds AArch64 UEFI, the kernel boards and
  QEMU 11, Cortex-M, RV32 and the namespace lab by hand; `CLAUDE.md` keeps the host
  compilers, the x86-64 UEFI build and a pointer per block (22,633 bytes to 20,142).
  The status rows are one sentence, their detail in `plan/history.md` ("Status-row
  details"). `plan/reviews/README.md` indexes the reports with open counts and how they
  were counted.
- [x] The four directories whose include path differs (`async-io` to `vtr/io/`,
      `executor` to `vtr/exec/`, `simulation` to `vtr/sim/`, `netstack` to `vtr/net/`),
      and the namespaces that differ (finding 6). Write a decision record: rename, or keep
      the names and list the mapping in `libraries/README.md`. Renaming touches published
      target names and every include, so keeping them is the likely outcome. Done
      2026-12-11: decision 0062 (proposed, decided by Claude under the delegation) keeps
      them; `libraries/README.md`'s "Names that differ" maps directory, target, include
      path and namespace for the sixteen components that differ.

## Code structure

- [x] Superseded: phase 11b's L1 (decision 0124) removed `notifying_buffer_pool` and
  its header, so no pairing remains. The item was: keep the checked fixed-storage
  setup/release in notifying_buffer_pool.hpp
  (`notifying_buffer_pool` constructor and `released`) paired with
  `libraries/core/pools/include/vtr/pools/buffer_pool.hpp`
  (`buffer_pool` caller-storage constructor and `release_thunk`). Extract shared
  pools-internal machinery when these ownership semantics next change. Joint tests
  are `pools_test` and `pools_notifying_test`; preserve default concrete identities,
  allocation behavior and inactive code/data, with actual fixed/paged consumer
  comparisons and layouts on both pointer widths. Selected paged release already
  delegates its original implementation; this item does not require a broad refactor.

## Slow and load-sensitive tests

- [x] `test_careless.test_results_come_as_they_are_ready` waits for `c`'s result, no longer
      for the file that `c` touches (2026-12-28), and
      `test_what_still_runs_at_the_end_is_ended` until the new program's environment
      stands in `/proc`. Each had failed once on a busy machine; ten runs of both green.
- [x] `console_stall_qemu` no longer takes a busy host for a stuck console (2026-12-28).
      It failed twice in two runs on the Windows PC at load 20 to 30: it called each write
      of 20 ms or more a wait, and the host had stopped the image for up to 97 ms, 47 and
      83 times, before the pipe was full. Now all 8,192 writes have to come back within 7 s
      (waiting anew for each behind the full pipe takes minutes), and the console has to say
      what it lost. Green on its four boards and six at once at load 28; its mutants are
      killed as before.
- [x] `exfat_torn_test` runs as three tests, 7 to 24 s each on linux-gcc at load 15 on the
      Windows PC (2026-12-26). It was one of 51.8 s alone at load 4, and timed out at
      120 s in the outer tier at load 10.
  - [x] `m1_sim_week` under a minute: under ASan it runs 300 clients through the same
    days, flaps and renewals (`sim/long_runs.cpp`, `sanitized`); linux-gcc and
    linux-clang keep 1,000. Alone at a 1-minute load of 1 to 2 (2026-12-21): linux-asan
    18.2 s (56.1 s before), linux-gcc 14.3 s, linux-clang 6.8 s. Detail and the open
    gate-load measurement: phase 12g's item.
- [x] `test_cable_trial.py`'s sweep plays its trials, without a clock (2027-01-01). It had
      failed three times under load, for two causes: a program that looks every so often
      missed a short outage, and `cable_trial.py` told of a change after `ip` had
      returned, behind a quick program's answer. It tells of it before now; a test has an
      `ip` that is slow on purpose. The one trial that still watches a real cable has it
      out for 1 s.

## 2026-12-19 pass after the public-reason diagnostics batch

- [x] Carried the canonical m1_sim_week timing item under "From phase 12d, the host
  compositions and vtr_app", now ticked: ASan runs a smaller size (18.2 s alone).

### 2026-12-19 pass notes and carry

Fresh audit after the M5 worker batch; checking stayed within the twenty-minute
budget: worktree creation at 09:16:43 UTC through final scan completion at
09:20:54 UTC bounds the checking window at 4 min 11 s (includes setup and recording,
not a stopwatch of scanner CPU time). Dependency checks passed in 155 s; release
passed in 26 s. No source change or ratchet widening. Size checked 1,860 files;
source lint checked 2,019 inputs. No fixed ratchet entries were reported, so no prune
was needed.
The remaining lint counts are header-comment 1, header-bodies 20, stranded-comment 0,
out-name 22, heavy-include 2, value-call 8 and await-operand 9. Coverage's full `all`
row is types 1610/2706, functions 2446/4576, one-line 1104/3433.

The fresh worktree was configured with linux-gcc for metadata only. Before that,
compliance reported 21 missing names and explicitly warned that ctest names were not
checked; after configure, `compliance.py check` passed. These were not matrix defects.
Release passed; decisions and their index agree on three proposed records (0053,
0054, 0082). `adhoc.py list` reports historical merged documents with open-item counts,
not ten active branches. No branch or worktree was deleted.

The partial/untested lookup found 22 lines: 11 in 13f, six in 11, three in 13h,
one in 13 and one in 13c. The substantive partial mechanisms remain under unticked
items. The one `untested` child below a ticked ancestor is already open under 13h's
C1/C2: path-scoped instruction loading. The other 13h matches describe future check
behaviour and exit criteria, rather than implementation claims. No scope was moved.

Outer status was read in the main checkout at a3f3eebe:
six stages had work left: format 5 units, linux-gcc 1130 units, tidy 807 units,
linux-tsan/linux-fma/kvm-x86_64 builds out of date. linux-clang was done; regenerate,
deps and compliance always run. This snapshot does not replace the lead's ongoing
validation or claim that an unfinished stage passed. The audit worktree's unbuilt
status was not used as main's progress.

- Carry the existing size exceptions and Code structure extractions to a pass
      with time for each component's inner and footprint checks; this audit performs
      no partial extraction. Existing release and comment backlogs remain ratcheted.
- Carry the existing 13h C7 note claiming none of the skills has run: the upkeep
      part is stale (the trend table records three passes); the board-skill portion
      still needs its own evidence. Split or correct it in the owning phase without
      treating upkeep as evidence for board validation.
- Leave proposed decisions 0053, 0054 and 0082 for the owner; this pass neither
      accepts them nor changes protocol deviation rows. Existing live worktrees and
      the two prunable worktree registrations remain untouched; deletion needs the
      owner's authorization.

No unimplemented clone/uncalled-API scans were approximated. No image build, test,
QEMU run or mutation was needed for this text-only audit. Generated indexes and
finished-phase placement were checked by the dependency/document checks; no
regeneration repair was indicated.

### 2026-12-19 pass after the trace-cache batch

Fresh upkeep at 104c363a after eight worker merges since the prior audit. Counts
remain unchanged. Checking began at 10:30:45 UTC and ended at 10:33:19 UTC
(2 min 34 s elapsed), including instruction/entrypoint reading, metadata configure,
scans, interim recording, merging main 1969d94f and its document check. Final
record editing and commit verification follow that window. Dependencies passed in
114 s, including 1,178 tool tests in 73.124 s, 120 libraries with zero errors and
source checks over 2,019 inputs. The dependency stage's source scan includes size;
its decision, document, index and source scans were not repeated independently.
No stale ratchet entries were reported, so no prune was needed. Source size has
11 file and 17 function exceptions. The linux-gcc configure was metadata only
(1.4 s configuring, 1.2 s generating); no targets built. Coverage's `all` row remains
types 1610/2706,
functions 2446/4576 and one-line 1104/3433. Release passed in 25 s, with 464 findings
held by the ratchet. The release trend columns count components held per scan,
except `known`, which counts its three named entries. The lint trend columns count
files per check, rather than individual findings; the label above now says so.

Decisions and their index still agree on three proposed records (0053, 0054,
0082), out of 106 numbered records. Compliance passed after configure, including
ctest names; no provisional missing-name scan was run. The 22 partial/untested
matches retain the prior classification: 11 in 13f, six in 11, three in 13h, one
in 13 and one in 13c. The one open gap under a ticked ancestor remains 13h C1/C2's
path-scoped loading. This pass does not resolve or narrow those gaps.

The read-only main-cache outer snapshot at 10:31:08 UTC, main 104c363a, showed
format, GCC, Clang, tidy, TSan and FMA done; KVM had 163 units left. Regenerate,
deps and compliance always run. This is a snapshot of the lead's ongoing outer,
not a claim that the full outer finished. This worker ran no outer or last line.

All ten ad-hoc documents are historical merged branches with no worktrees;
there are no index/document disagreements. Eight worktree registrations remain,
including two prunable ones; three of seven local branches are merged into main.
No branch or worktree was deleted. No scope, API or ratchet was changed.

- Carry the earlier size extractions, release/comment backlogs, ResourceWarnings
      and stale 13h C7 wording above. The warnings recur in this pass, including
      `tools/ci/run.py`'s Ledger and excerpt readers. Fixing tool file lifetimes
      needs the existing persisted-ledger and diagnostic-log tests, outside this
      text-only pass.
- Proposed decisions still need the owner's acceptance; deletion and published
      API rename authority are unchanged. No owner action is needed for this audit.

### 2026-12-19 pass after the validation-tool batch

Fresh E3 audit at 019808f8 after ten implementation/review merges. Counts remain
unchanged from 104c363a. Checking began at 12:05:00 UTC and ended at 12:07:24 UTC
(2 min 24 s), including metadata setup, scans, initial notes, the up-to-date main
merge check and the first document check; final recording and commit verification
follow that window. Commands ran at nice 10. Dependencies passed in 93 s, including
1200 tool tests in 75.326 s, 120 libraries with zero errors and source checks over
2019 files. The covered size/source, decision, index and document scans were reused;
no stale entries called for prune or generator repair. The linux-gcc configure was
metadata only (1.5 s configuring,
1.1 s generating), before compliance, which passed with ctest names checked.
Release passed in 11 s, holding 464 findings: 82 components for names-line,
77 for headings, 47 for test-files and 30 for config-valid, plus three known entries.
Size exceptions remain 11 files and 17 functions. Lint's other 62 file/check entries
are header-comment 1, header-bodies 20, stranded-comment 0, out-name 22,
heavy-include 2, value-call 8 and await-operand 9. Coverage's sole retained `all` row
is types 1610/2706, functions 2446/4576 and one-line 1104/3433.

Compliance has zero problems: 1423 met, 30 partial, 12 unmet, two untested and
24 deviation rows; the other statuses are 109 n/a, 14 not done and 57 not offered.
The numbered decision records and index agree on 0053, 0054 and 0082 still proposed
out of 106 records; the template is excluded. The 22 partial/untested matches retain
the prior classification (11 in 13f, six in 11, three in 13h, one in 13 and one in
13c). The one open gap beneath a ticked ancestor is 13h C1/C2's path-scoped loading;
the other substantive gaps are under open items. No claim was promoted.

The lead's read-only outer snapshot, captured at 12:04:15.814478 UTC at full revision
019808f81ad830d5d4b061805a5d10c2eb51660b, returned exit 3. Format was done;
six runtime stages were not current: GCC 1130 units, Clang 1131 units, tidy's
barrier_asm_check compiler contract, TSan 8 units, FMA 11 units and KVM 163 units.
Regenerate, deps and compliance always run. Snapshot source:
/tmp/vtr-m5-upkeep-outer-snapshot.json. The lead reports that the earlier 488 s outer
passed every stage except intermittent events GCC; the merged fix passed the named
GCC/Clang IPv4/IPv6 events checks. Full outer remains pending after the coherent
validation batch, including cold CI prerequisites; those owning gaps already live in
phase 12g. This audit ran neither outer nor last line and makes no outer-green or
milestone claim.

All ten ad-hoc documents describe merged branches, none with worktrees; no index
disagreement. Eight worktree registrations include this audit's own entry and the two
existing prunable registrations. At the base, three of seven local branches are
merged into main, including the audit branch before its documentation commit; after
that commit the audit branch is ahead. Unrelated live worktrees and branches remain
untouched. No generator repair, scope move, API change or ratchet change was needed.

- Carry the existing size extractions, release/comment backlogs and stale 13h C7
      wording from the preceding passes; this documentation-only pass does not perform
      component extractions or board validation.
- ResourceWarnings recur in check.py:1036, ci/run.py:183 and :228,
      tests/test_decisions.py:165 and interim.py:85, plus unittest pipe readers.
      Retain the earlier tool-file-lifetime carry and its persisted-ledger/log tests.
- Proposed decisions remain for the owner; published renames and worktree/branch
      deletion still require their existing authority. No owner action is needed for
      this audit.

Logs: /tmp/vtr-m5-upkeep-{configure,coverage,summary,compliance,adhoc,release,deps}.log;
full dependency and release details are in this audit worktree's build/ci-logs/.
Final document verification is /tmp/vtr-m5-upkeep-final-docs.log. No library build,
QEMU test, footprint measure, mutation or unimplemented clone/uncalled-API scan ran:
this audit changes only this record.

No clone or uncalled-public-API approximation was made. No image builds, QEMU,
performance measurements, footprint checks or mutation execution were run:
this pass changes only the upkeep record. Generated-index and document checks
found no repair to make. Tests of runtime behaviour remain the lead's work.

### 2026-12-19 pass after the lifetime and diagnostics batch

Fresh audit at 06423f03 after ten implementation/review merges. Ratchet and compliance
counts remain unchanged from 019808f8; rounded coverage percentages hide small changes.
Checking began at 19:18:52 UTC and ended at 19:20:57 UTC (2 min 5 s), including
instruction reading, metadata setup, scans, initial record editing, the up-to-date
main merge check and document verification. Final result transcription and commit
verification follow this window. Commands ran at nice 10. Dependencies passed in
96 s, including 1208 tool tests in 75.484 s, 120 libraries with zero errors and
source checks over 2029 inputs. Covered size/source, decision, index and document
scans were reused rather than rerun; no stale entry required prune or generator
repair. Build-target labels held 21 of 1135 tests with no targets, all ratcheted.
The current coverage `all` row is types 1613/2709, functions 2456/4586 and one-line
1099/3429, versus 1610/2706, 2446/4576 and 1104/3433 in the preceding pass.
The metadata-only linux-gcc configure completed in 1.3 s configuring and 1.1 s
generating before compliance checked ctest names. No library target built.

Release passed in 11 s: zero failures, 464 findings held by the ratchet. Its columns
count held components per scan (82 names-line, 77 headings, 47 test-files and 30
config-valid), plus three known entries. Size exceptions remain 11 files and 17
functions. Source ratchets remain 294 history, 291 type-comment and 726 short-name
files; the other 62 file/check entries are header-comment 1, header-bodies 20,
stranded-comment 0, out-name 22, heavy-include 2, value-call 8 and await-operand 9.

Compliance passed with zero problems: 1423 met, 30 partial, 12 unmet, two untested,
24 deviation, 109 n/a, 14 not done and 57 not offered rows. The decision index and
106 numbered records agree on three proposed records (0053, 0054 and 0082).
The 22 partial/untested matching lines remain 11 in 13f, six in 11, three in 13h,
one in 13 and one in 13c. The substantive open gap under a ticked ancestor remains
13h C1/C2's path-scoped loading; 13h's other matches describe reporting conventions.
The remaining substantive matches sit under open items. No gap was closed.

The lead's read-only outer snapshot at about 19:15 UTC, revision ab7af8ae, returned
exit 3: seven stages had work left. Format had 20 units; GCC, Clang, TSan, FMA and
KVM builds were out of date; tidy's barrier_asm_check compiler contract was not
current. Regenerate, deps and compliance always run. The source and provenance are
/tmp/vtr-m5-upkeep-current-outer.log and /tmp/vtr-m5-upkeep-current-outer-meta.md.
Later review and lesson merges were text only. This dated cache observation is not
a full outer pass; the empty isolated audit cache was not substituted for it.

Current validation work in phase 12g remains open: root-defined
`throw_lifetime_capacity_refused` fails compiler-contract manifest-owner lookup
before KVM tests; changed-file lint omits --cross and fails qemu-cortex-m configure;
the freestanding link probe's trailing --gc-sections defeats its intended no-GC
whole-library check. Intermittent host HTTPS handshake failures remain unresolved.
The diagnostic delivery and its named passing tests do not establish a causal fix.
The dated session-only held invocations are observations, not repository instructions
or waivers. No outer-green or M5 completion claim follows from this audit.

All ten ad-hoc documents describe merged historical branches, none with worktrees;
the index and document scans report no disagreement. Ten worktree registrations
include two prunable entries, this audit, and the retained HTTPS worker and detached
baseline. Four of eight local branches are merged into main at the base, including
this audit branch before its record commit. All unrelated branches, worktrees and
session stores were preserved. No scope, API or ratchet changed.

- Carry existing size extractions, release/comment backlogs and stale 13h C7
      wording; component work and board validation are outside this audit.
- Carry recurring tool-file-lifetime ResourceWarnings and their existing
      persisted-ledger/log-test requirements; fixing them is behavior work. They
      recur in check.py:1036, ci/run.py:183 and :228, tests/test_decisions.py:165,
      interim.py:85 and unittest pipe readers.
- Proposed decisions still need the owner's acceptance; published renames and
      branch/worktree deletion retain their existing authority. This audit itself
      needs no owner action.

Logs: /tmp/vtr-m5-upkeep-diagnostics-{configure,deps,release,coverage,compliance,
summary,adhoc}.log; detailed dependency and release output is in this worktree's
build/ci-logs/. No full outer, last line, QEMU, footprint, performance measurement,
mutation execution or broad optional scanner suite ran. Clone and uncalled-public-API
scans have not landed and were not approximated. This pass changes only this record.
Final document verification: /tmp/vtr-m5-upkeep-diagnostics-final-docs.log.

### 2026-12-19 pass after the public-reason diagnostics batch

*1 done: [in full](upkeep.md).*

Fresh text-only audit at ccba82bd after eight implementation/review merges. The
checking window began at 21:57:35 UTC with metadata setup and ended at 21:59:51 UTC
with final document verification (2 min 16 s). This includes scans and initial record
editing. Worker final record/commit verification ended at 22:00:02 UTC, total
2 min 27 s; later lead integration checks are separate. The linux-gcc configure
built no targets (1.3 s configure, 1.1 s generate).
Dependency-stage composition was read first; its covered size/source, decision,
index, document and tool checks were reused. No new stale entry or generator repair
was indicated. This pass changes only this record, with no source behavior changes,
pure moves, deletions, ratchet changes or phase edits.

Counts use scanner units: size JSON `files` and `functions` have 11 and 17 keys;
source ratchet objects count file/check entries: history 294, type-comment 291,
short-name 726, header-comment 1, header-bodies 20, stranded-comment 0, out-name 22,
heavy-include 2, value-call 8 and await-operand 9. The coverage `all` row is types
1613/2709 (59%), functions 2456/4586 (53%), one-line 1099/3429 (32%). These counts
match the preceding pass. Release passed in 10 s: zero failed and 464 held findings.
Release JSON `held` maps count components per scan: names-line 82, headings 77,
test-files 47, config-valid 30; `known` has three component entries.

Compliance check passed after configure, with zero problems. Summary rows: met
1423, partial 30, unmet 12, untested 2, deviation 24, n/a 109, not done 14 and not
offered 57. The 106 numbered decision files agree with the index; records 0053,
0054 and 0082 remain proposed. The plan gap scan has 22 matching lines (13f 11,
11 six, 13h three, 13 one, 13c one). The one substantive gap under a ticked ancestor
is still the unticked path-scoped-loading item under 13h C1/C2. The other 13h
matches describe conventions; other substantive matches are under open items.

Ad-hoc inventory lists ten historical merged branches, zero with worktrees and zero
index/document disagreements. Ten worktree registrations include two prunable
entries, the preserved HTTPS investigator at 0b5bbfdd, baseline at 4edce413 and this
audit. Four of eight local branches are merged into main at the base, including this
audit branch before its record commit. Nothing was removed; all unrelated worktrees
and branches were preserved. No session store was accessed.

The authoritative read-only outer snapshot is ccba82bd at 21:56:26 UTC,
/tmp/vtr-m5-upkeep-reason-outer.txt, from the lead's root build/ci-state cache.
Exit 3: seven stages have work left, format 32 units, GCC/Clang/TSan/FMA/KVM builds
out of date, tidy barrier_asm_check compiler contract not current; regenerate, deps
and compliance run every time. No isolated outer or last-line run replaced it.
Counts and passing audit checks do not establish tier or milestone completion.

- Carry existing size extractions, source/release/comment backlogs and stale
  13h C7 wording. No larger extraction or component validation was attempted here.
- Carry the existing four-provider memchr extraction item under Navigability;
  it needs component/ABI validation beyond this text-only audit.
- All three original intermittent HTTPS causal failures remain open. Diagnostic
  delivery and review provide no causal fix. Selected diagnostic costs remain open.
  The two dated held invocations in phase 12g remain session observations only.
- Carry recurring tool-file ResourceWarnings (check.py:1036, ci/run.py:183 and
  :228, tests/test_decisions.py:165, interim.py:85 and unittest pipe readers).
- Owner decisions remain proposed-record acceptance, published rename timing
  and branch/worktree disposal; this audit requests none of these actions.

Logs: /tmp/vtr-m5-upkeep-reasons-{configure,deps,release,coverage,compliance,
summary,adhoc,final-docs}.log; detailed dependency/release output is in this audit worktree's
build/ci-logs/. No source/runtime/cryptographic investigation, full-tree build,
QEMU, footprint, performance, mutation execution, scanner suite, held invocation,
outer or last line ran. Not-yet-landed clone and uncalled-public-API scans were not
approximated. Tests, QEMU runs and mutations: none for this text-only change;
dependency tool self-tests are recorded separately as scan evidence.

Dependencies passed in 105 s: 1213 tool tests in 84.095 s, 120 libraries with zero
errors, source checks over 2032 files and size self-test passed. Linux-gcc's 1139
ctest names match its manifest; 21 tests name no targets, all held by the ratchet.
No source prune or generator repair was needed. Final document verification passed
after the record edit; only the covered document scan was repeated for that change.

### 2026-12-21 pass after the TAP review batch

Fresh bounded audit of 3040b62d80cb62238b597274eaf23390000c0006. Checking began
at 03:51:59 UTC and final scan collection ended at 03:54:57 UTC (2 min 58 s),
including metadata setup, dependency execution and its yielded-job handoff, remaining
scans and count inspection. Final recording/commit verification ended at 03:56:04 UTC,
4 min 5 s from the recorded start. Preliminary instruction reading preceded that
start and was not separately timed. Later lead integration checks are separate.
All scans ran
at nice 5. Linux-gcc metadata configure passed (1.4 s configure, 1.2 s generate),
building no library targets. Main merge check was already up to date.

Dependency composition was read first. Its size/source, decision, index and document
checks were reused once; no stale ratchet entry required pruning or regeneration.
Deps passed with owning actual exit 0 in 111 s: 1243 tool tests in 91.028 s,
120 libraries with zero dependency errors, size self-test passed and source checks
over 2035 files passed. All 1145 linux-gcc ctest names match the manifest; 21 tests
name no targets, all ratcheted. The checks execute tool fixtures, not runtime
mutation execution or the held diagnostic stream.

JSON shapes were inspected before counting. Size exceptions have 11 `files` and
17 `functions` keys. Source ratchets count files per check: history 294,
type-comment 291, short-name 726; the remaining 62 are header-comment 1,
header-bodies 20, stranded-comment 0, out-name 22, heavy-include 2, value-call 8,
await-operand 9. Coverage's `all` row is types 1612/2709 (59%), functions
2454/4581 (53%), one-line 1094/3422 (31%). Release passed in 10 s, zero failures,
464 held findings; its `held` maps count components: names-line 82, headings 77,
test-files 47, config-valid 30; `known` has three entries. Release also passed
35 tool tests in 2.997 s.

Compliance passed after configure with zero problems and ctest names checked.
Summary rows: met 1423, partial 30, unmet 12, untested 2, deviation 24, n/a 109,
not done 14, not offered 57. The 107 numbered decisions agree with the index;
0053, 0054 and 0082 remain proposed for the owner. Plan gaps retain 22 matching
lines (13f 11, 11 six, 13h three, 13 one, 13c one), including one substantive
unticked gap beneath a ticked ancestor: 13h C1/C2 path-scoped loading. The other
13h matches describe conventions; other substantive matches have open parents.

Ad-hoc lists 11 documents: ten historical merged, vtune-profile active, all shown
without worktrees by that tool. The git inventory separately shows vtune-profile's
live worktree, so its tool field does not prove worktree absence. Document/index
checks report zero disagreements. There are 23 git worktree registrations, one
marked prunable, and six of 20 local branches merged into main at the base
(including this audit branch before its record commit). No disposal was attempted.

Outer remains the lead's read-only main3040b62d snapshot at 03:51:05 UTC,
actual exit 3, /tmp/vtr-m5-upkeep-after-tap-outer-status.log: seven stages have work
left, format 1873 units, GCC/Clang/TSan/FMA/KVM builds out of date and tidy's
barrier_asm_check contract not current; regenerate/deps/compliance always run.
The two named M6 diagnostics are NOT RUN, not passes. This worker ran no outer,
last line, library builds, QEMU, footprint, benchmark or runtime mutation execution.
No clone or uncalled-public-API scanner was approximated. This pass closes no M5
item and does not adopt any off-main prototype or replace its correctness review.

Existing size extractions, source/release/comment ratchets, stale 13h C7 wording
and tool-file-lifetime warnings remain in their existing homes above. Warnings
recur in check.py:1036, ci/run.py:186/:231/:986, test_decisions.py:165 and
interim.py:85; tool behavior repairs require their existing tests. No source fix,
generator repair, ratchet edit, phase-file edit or PLAN regeneration was needed.
Only this upkeep record changed; no owner approval is requested by this audit.
All unrelated trees, branches, prototype artifacts and session stores were preserved.

Immutable logs share /tmp/vtr-m5-upkeep-after-tap- with suffixes configure.log,
deps.log, deps-full.log, coverage.log, release.log, release-full.log,
compliance.log, summary.log, adhoc.log, gaps.log, worktrees.log, merged.log and
branches.log. Covered scan details are retained in deps-full.log/release-full.log.
Final record verification is final-docs.log under that prefix. Tests, QEMU and
mutations for the change: none, text only; tool self-tests are scan evidence above.

### 2026-12-21 pass after the selected source-wait review

Fresh worker at f2e238064101ed74a670063cc9ba7b3884ad3e39. Task entry was
09:04:28 UTC (direct monotonic uptime 240033.46 s), before instruction reading.
Checking began at 09:04:57 UTC (240061.92 s); final scan collection ended at
09:08:16 UTC (240261.02 s): 199.10 s checking, including metadata setup,
scan execution, yielded-job handoff and bounded count inspection. Final record/commit
verification ended at 09:09:02 UTC (240307.77 s): 274.31 s total from task entry,
including preliminary reading and final recording/verification. The lead appended
these final handoff values during integration; later lead checks are separate.
Scratch plan 5bcb1be9 preceded long work; its
deletion was staged before document scans. Main merge was already up to date.

All scans ran at nice 5. Linux-gcc metadata configure passed without building
library targets. Dependency composition was read first; its size/source, decisions,
indexes and document checks were reused once. No pruning or regeneration was needed.
Deps actual exit 0 in 106.059 s: 1243 tool tests in 87.240 s, 120 libraries,
zero dependency errors, size self-test passed, source checks passed over 2045 files.
All 1148 linux-gcc ctest names match; 21 tests name no targets, all ratcheted.
These fixtures are ordinary tool tests; no runtime mutation execution was performed.

JSON keys, types and nested lengths were inspected before counting. Size exceptions
retain 11 files and 17 functions. Source ratchets count files per check: history 294,
type-comment 291, short-name 726; the remaining 62 comprise header-comment 1,
header-bodies 20, stranded-comment 0, out-name 22, heavy-include 2, value-call 8,
await-operand 9. Coverage's all row: types 1620/2717 (59%), functions 2458/4599
(53%), one-line 1097/3435 (31%). Release actual exit 0 in 9.346 s, zero failed,
464 findings held; nested held maps count components: names-line 82, headings 77,
test-files 47, config-valid 30; known has three entries. Its 35 tool tests passed
in 2.853 s. Compliance actual exit 0 in 1.853 s after metadata configure, zero
problems. Summary: met 1423, partial 30, unmet 12, untested 2, deviation 24,
n/a 109, not done 14, not offered 57.

The 109 numbered decisions agree with the index; only 0082 remains proposed.
0119 supersedes 0053/0054; 0120 is auto-accepted. Open-phase gap inventory retains
22 matching lines (13f 11, 11 six, 13h three, 13 one, 13c one); one substantive
unticked gap is beneath a ticked ancestor, 13h C1/C2 path-scoped loading. Other
13h matches describe conventions; other substantive matches have open parents.
The initial recursive gap query also included archives; gaps-open.log corrects
its scope to the required plan/phase-*.md inventory.

Ad-hoc lists 11 documents: ten historical merged, vtune-profile active; all shown
without worktrees by that tool. Git separately shows vtune-profile's live tree.
Document/index checks report zero disagreements. Git inventory has 30 worktree
registrations, one prunable, and ten of 25 local branches merged into main after
the scratch commit (this audit branch is therefore excluded from merged count).
No cleanup was attempted. Existing size, source/release/comment, 13h C7 wording
and tool-file-lifetime backlogs retain these repeated observations in their
canonical homes; no duplicate task or behavior repair was added.

Outer is the unchanged lead main f2e23806 snapshot at 09:03:45 UTC, actual exit 3,
/tmp/vtr-m5-upkeep-after-source-outer-status.log: seven stages have work left;
format 1883 units; GCC/Clang/TSan/FMA/KVM builds stale; tidy barrier_asm_check
contract not current; regenerate/deps/compliance always run. Named M6 diagnostics
remain dated NOT RUN observations. No outer, last line, library build, runtime
mutation execution, QEMU, footprint or benchmark ran. Future clone/dead-public
scans were not approximated. No functional M5 item closes: root/HTTP/exchange-native
source migration and independent parts remain open. Prototype criteria were not
replayed or disposed of. No phase scope or policy changed.

Raw logs use /tmp/vtr-m5-upkeep-after-source- with suffixes configure.log, run.log,
deps.log, deps-full.log, coverage.log, release.log, release-full.log, compliance.log,
summary.log, adhoc.log, gaps.log, gaps-open.log, worktrees.log, merged.log and
branches.log. run.log preserves each owning exit and direct duration; owning exec
5887 terminated with actual exit 0. Covered details are in deps-full/release-full.
Only this record remains changed from base; scratch was temporary. No source,
ratchet, shared index, phase or lead-owned generated file required correction.
All unrelated trees, branches, artifacts and session stores were preserved.
Tests, QEMU and mutations for the change: none, text only. Final metadata checks
are retained in final-docs.log under the same prefix.

### 2026-12-21 pass after the HTTP source-bindings batch

Fresh worker at 7082d60a; the previous pass scanned f2e23806. Times are local (-08:00):
task entry 10:28:31, checking began 10:28:45, the last scan ended 10:31:23 (158 s, the
linux-gcc configure included). `ci.sh deps` exit 0 in 106.5 s, release 9.5 s, compliance
1.9 s after the configure, coverage 1.4 s.

Against the previous pass:

- Unchanged: size, lint, dependency, compliance, release, gap and ad-hoc counts. The 62
  other ratcheted files are still header-comment 1, header-bodies 20, out-name 22,
  heavy-include 2, value-call 8, await-operand 9. Compliance's other rows: n/a 109, not
  done 14, not offered 57.
- Coverage: types 1631/2726, functions 2477/4634, one-line 1103/3459 (was 1620/2717,
  2458/4599, 1097/3435); the percentages are the same.
- Decisions: 111 records, two more, both `auto-accepted`; 0082 is still the one
  `proposed`.
- Tests: 1159 ctest names on linux-gcc and linux-clang, 11 more; source checks read 2065
  files, 20 more. 1243 tool tests, the same.
- Worktrees 37, seven more, one prunable; local branches 31, six more, with 16 merged
  (`main` itself counted). None was deleted: that needs the owner (13h's E4).

Outer tier, from the lead's read-only snapshot at 7082d60a taken 10:28:21: format,
linux-gcc and linux-clang done; left are tidy (51 units), linux-tsan (8 units),
linux-fma and kvm-x86_64 (builds out of date); regenerate, deps and compliance run
every time.

Fixed, in commits of their own:

- The hello-web twins' read-to-end loop is one helper,
  `examples/hello-web/sim/read_all.hpp`, for the eight copies that cleared the lease and
  `tls_client.hpp`'s over fresh leases. Left: `events_twin.hpp`'s
  `upstream_connection` (reads to the blank line, then reuses the lease) and
  `live_log_twin_test.cpp`'s `read_until`
  (reads to a marker) stop on content, not at the end; `memory_test.cpp`'s `exchange`
  counts pool allocations, which a helper's frame would join.
- `vtr/http/server.hpp` went from 998 lines to 638: what a handler sees moved to
  `vtr/http/handler.hpp`. Four programs keep their sized symbols, frames and section
  sizes on both compilers; Clang's allocated bytes are identical but for the build id,
  GCC emits the same functions in another order.
- `retained`'s comment said the request's head was in the detached buffer; it is in the
  request's arena.

Not fixed: `vtr/tls/connection.hpp` is at 1,000 of its 1,000 lines (13h's D11 and D15
have it). `tools/ci/run.py --help` was already an item in `plan/tools.md`; it gained the
evidence. No outer or last-line run, QEMU, benchmark or mutation run.

The worker's final record and commit verification ended 10:48:55, 20 min 24 s after entry,
the fixes and the 461 s `gate http` included.
