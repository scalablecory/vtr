# 08: Documentation and planning system as an agent's map

Read-only audit of `/home/cory/.worktrees/vtr/agent-workability`. Base commit 730e3108; during the audit HEAD moved to a1c940ab, which only adds `plan/adhoc/agent-workability.md` and its index row. Nothing was built, configured or run from the tree's tools. Scripts are in `/tmp/claude-1000/s/743111708365/scratchpad/s/` (`links.py`, `paths2.py`, `anchors.py`, `comps.py`, `dec.py`, `dec2.py`, `ver.py`, `readme.py`, `plan.py`, `partial.py`, `matrix.py`, `growth.sh`).

## Coverage

| Read in full | Measured by script | Sampled |
|---|---|---|
| `CLAUDE.md`, `README.md`, `PLAN.md`, `plan/rules.md`, `plan/upkeep.md`, `plan/reviews/2026-12-11-navigability.md`, `plan/reviews/README.md`, the new-library skill, `vtr-worker.md`, `libraries/`, `hal/`, `platforms/`, `examples/`, `tools/`, `tests/`, `hardware/`, `design/`, `research/` READMEs, `design/dependency-rules.md`, `research/FORMAT.md`, `research/register.md`, the decisions index and template | All 525 tracked Markdown files (links, anchors); 98 component READMEs and CHANGELOGs; 80 decision records; 49 compliance matrices (1,544 rows); 18 phase files and `upkeep.md` (500 checklist items); 106 `project()` versions; git history of 16 documents | `design/architecture.md` (sections 3.2, 4.1, 5, 6, 8.1, 16, 18, 19), `plan/milestones.md`, `plan/history.md`, `plan/phase-13b`, `plan/phase-10`, `plan/adhoc/README.md`, the compliance README, `standards.md`, READMEs of tcp, netstack, crypto, gpsdo, dhcp, virtio, tls CHANGELOG |

Not examined: `plan/reviews/` report bodies, `plan/done/`, `design/hardware/`, `research/projects/`, `design/streaming-filters.md`, the debug-network and adversarial-review skills beyond grep.

## Summary

The mechanical layer of the map is in very good shape. Every relative Markdown link resolves (795 of 795). Every component has a README and CHANGELOG whose version matches CMake (106 of 106). Every one of 1,895 quoted test-case names in the compliance matrices exists in the tree. The tool names and flags in `CLAUDE.md` and `tools/README.md` match the scripts' argument parsers. Where a script checks a fact (`check_release.py`, `compliance.py check`, `check_deps.py`), the fact is true.

What is degrading is everything no script checks:

- **Hand-kept indexes are behind.** The area table, the hal table, the platform and example lists, the review index (20 of 44 reports missing), the compliance index (11 of 49 matrices missing) and the upkeep list are all stale.
- **Rules live in several places and have drifted.** The same rule is stated in up to five documents, and at least nine have diverged in meaning. No document says which wins.
- **"Proposed" has lost its meaning.** Every decision since 0041 (40 of 80) is `proposed`, and all of the code written since depends on them.
- **Plan files are turning into history.** 54% of phase-file text is ticked items. The phase an agent must read for the M5 path is 47.7 KB with no open item.
- **The architecture draft is unmarked.** It carries one pointer to a decision in 1,074 lines, and it still shows the original roadmap, layout and "open decisions".
- **Reading cost is high.** A task asks for about 185 to 215 KB of documents before the first edit, more than the TCP library's whole source (144 KB).

## Findings

Severity is the cost to a fresh agent. "Verified" means checked against the tree with the command given; "suspected" means a heuristic.

### 1. `plan/upkeep.md` and `tests/README.md` describe files that no longer exist (high, verified)

`plan/upkeep.md:38-51` lists as open the splits of `tcp_test.cpp` (5,101 lines), `ipv6_test.cpp`, `ipv4_test.cpp`, `tcp.cpp`, `stack_ipv6.cpp` and `http2/src/connection.cpp`. All were split on 2026-12-12:

- `ff0a9963 merge: tcp_test.cpp split into eight section files`
- `d55c0deb merge: netstack ipv4 and ipv6 tests split into section files`
- `1eeacada netstack: split stack_ipv6.cpp by protocol`
- `187fc336 http2: split connection.cpp into receive, headers and send`

`wc -l` shows `tcp.cpp` at 661 lines beside `tcp_input.cpp` (686) and `tcp_output.cpp` (571), and the largest TCP test file at 970. Only the `sim.cpp` sub-item carries a "Done" note. Still genuinely open are `fat.hpp` (1,782), `exfat.hpp` (2,039) and `class stack`.

`tests/README.md:36-39` says the opposite of the rule: "The largest test files (`tcp_test`, ..., `examples/web-app/sim.cpp`) are not split". `plan/reviews/README.md` still counts navigability findings 1 and 3 as open.

Cause: the splits were done by worker branches, and the list that tracks them was not touched. Recommendation: tick each sub-item with its commit; delete the "Large test files" section of `tests/README.md`.

### 2. Half of the decision records are `proposed`, and the code depends on all of them (high, verified)

`dec.py`: 80 records, 40 `accepted` (0001 to 0040) and 40 `proposed` (0041 to 0091). Record and index agree on every status, and no row or file is missing. The proposed half covers IPv6 (0043), the crypto contracts (0045), X.509 (0046), TLS (0047), HTTP/2 (0048), storage (0051), QUIC (0063), USB (0070), SD (0080) and xHCI (0091). M4 was declared on top of 0045 to 0047.

Three documents give three definitions of acceptance:

- `design/decisions/README.md:8`: "A decision is `accepted` when it is committed with the code or plan change that relies on it."
- `plan/rules.md:84-87`: "A decision record written and accepted in the same session by the implementer is a proposal."
- `CLAUDE.md`: "A decision record you wrote is a proposal until the owner accepts it." `vtr-worker.md:53` says the same.

By the first, all 40 are accepted. By the other two, none can be without the owner, and nothing queues them for the owner. An agent cannot tell a settled design from one it may reopen.

Numbers 0067 to 0069, 0071 to 0074 and 0076 to 0079 are unused, and nothing cites them (`rg` found no reference), so the gaps are harmless but unexplained.

Recommendation: the owner accepts in bulk or names the ones in doubt; fix process step 2 in the decisions README; add a line to the index saying gaps are numbers reserved by parallel branches.

### 3. `design/architecture.md` is not marked where it is overridden (high, verified)

The header comment (lines 1-3) says decisions override it "and this document is amended with a pointer to the record". `git log` shows two commits ever, and `rg` finds one pointer (line 986, decision 0025). Ten statements sampled:

| # | Architecture statement | Tree or decision | Marked? |
|---|---|---|---|
| 1 | Section 18: `libraries/buffer/`, flat | `libraries/<area>/<name>/` (0024) | no |
| 2 | Section 18: `platforms/x86-uefi/`, `arm-qemu/` | `x86_64-uefi`, `aarch64-uefi` | no |
| 3 | Section 18: `tests/conformance/`, `simulation/` | `freestanding`, `integration`, `interoperability`, `audio-model` | no |
| 4 | Section 18: `examples/bootable-web-app/` | `examples/web-app/` | no |
| 5 | Section 18: `research/hardware/`, `community/`, `failure-patterns/` | none exist | no |
| 6 | Section 16: phase 3 is HTTP on Linux, 7 is crypto and TLS, 10 is storage | `PLAN.md`: 3 native boot, 7 multicore, 10 TLS, 12 storage | no |
| 7 | Section 19 lists timer architecture, first physical NICs, storage model, crypto provider contracts, coroutine ABI, release topology as open | decided by 0015, 0060, 0051, 0045, 0013, 0003 | no |
| 8 | Section 5: `http` holds HTTP/1.1, 2 and 3; `storage`; `arch-x86`; `device-tree` | `http` and `http2` (0048); `block`; `hal/x86_64`; `devicetree` | no |
| 9 | Section 6: `Task`, `IoStatus`, `transport.receive(std::move(lease))` | snake_case (0002); stream contract of 0011, 0054 | says "illustrative" |
| 10 | Section 4.1 dependency rules; section 8.1 sans-I/O TCP | matches `rules.json` and `tcp::connection` | still true |

Eight of ten are wrong or superseded with no marker. Section 16 is the worst: an agent that reads "Phase 7" there gets a different phase from `PLAN.md`'s.

Recommendation: do not maintain 106 KB of prose. Put a table at the top mapping each section to "still governs", "superseded by NNNN" or "historical, see PLAN.md", and replace sections 16, 18 and 19 with pointers.

### 4. The area and backend tables miss components (medium, verified)

`comps.py`, 98 component directories against the READMEs and `cmake/registry.json`:

- `libraries/README.md` area table: `dhcp6` and `dns` are missing from the `net/` row (line 16). The "Planned libraries" table still lists `dns` as phase 9 future work and `quic` twice (lines 102, 118).
- `hal/README.md` backend table: no row for `hal/lan95xx` or `hal/sdhci`. Both appear only inside the "Planned" `usb` row and in `libraries/README.md`.
- `platforms/README.md`: no row for `platforms/rp2350-gpsdo-hat`.
- `examples/README.md`: no entry for `examples/https`.
- `registry.json` agrees with the directories exactly (98 of 98; the 8 extra names are platforms).

The registry calls the machine kind's list `native`, `vtr_library` calls it `KIND machine`, and `dependency-rules.md` calls it `machine`. The skill uses both words in adjacent bullets (lines 40 and 43) without saying they are the same thing.

Recommendation: generate the area and backend tables from the registry plus one "Summary:" line per README, as `check_release.py` already reads "Untrusted input:" lines. Until then, add a presence check to `ci.sh deps`.

### 5. Top-level and directory READMEs carry phase numbers and status from before the restructure (medium, verified)

| Place | Says | Now |
|---|---|---|
| `README.md:10` | "Phase 9 (protocol completeness) is next"; M4 not mentioned | Phase 9 closed and M4 declared, 2026-12-13 |
| `README.md:54` | "None are supported today" | Several QEMU machines are tested (q35, `virt`, `raspi3b`, `xlnx-zcu102`, `mps2-an505`); "supported" is the owner's word to define |
| `README.md:69` | areas "(core, io, net, platform, time, media)" | also `security`, `storage` |
| `README.md:83`, `libraries/README.md:77` | "Only a few early libraries have directories so far"; "a stub README" | 98 components |
| `platforms/README.md:8` | "Everything up to phase 12 runs on QEMU" | through 13g |
| `platforms/README.md` table | clouds "13", hardware "14" | 14 and 15 |
| `hal/README.md:51-56` | `vmbus` 13, `ena`/`mana` 13, `rp2350/` planned for "8, 14" | 14; `hal/rp2350` exists |
| `libraries/README.md:121,124` | `iocp` 13, `flash` 14, `web` 12 | 11c, 12, 12d |
| `hardware/README.md:14` | "In design (ad-hoc branch `gpsdo-hat`)" | merged 03e39a1a; now phase 13e |
| `design/README.md` | "Planned contents, all produced in Phase 0", 7 entries | 6 more documents and 2 directories exist |
| `research/README.md` | "Planned organization" with `hardware/`, `community/`, `failure-patterns/` | none exist |

Recommendation: remove phase numbers from directory READMEs (point to `PLAN.md`), and delete the "Planned" tables: `PLAN.md` is declared the source of truth for scope.

### 6. `milestones.md` lost its M2 heading; 29 links point at it (medium, verified)

`anchors.py`: 157 anchor links, 29 broken, all `plan/milestones.md#m2-definition` (`PLAN.md:142`, 27 CHANGELOGs, one finished phase). The heading was dropped in 459d8c76 (2026-12-09). M2's text now starts unlabelled at `plan/milestones.md:187`, under "## M3 definition".

The file has no M5 section. `CLAUDE.md` says milestone definitions are there; M5's definition is the 491-character row at `PLAN.md:145`. The sections are ordered M1, M4, M3, (M2), M1c, M1b.

`PLAN.md`'s milestone table marks M1c and M2 "(declared ...)" in bold but not M3 or M4, though both are declared.

The M4 definition's criterion 7 (`plan/milestones.md:79`) requires `tools/ci.sh all`, which `tools/ci.sh:196` rejects: "'all' is gone (2026-12-12)".

Recommendation: restore the heading, add M5, order the sections, mark M3 and M4 declared.

### 7. Ticked does not mean done, and the phase files are mostly history (medium; counts verified, "partial" count suspected)

`plan.py` over the 17 open phase files and `upkeep.md`: 206 KB, of which 112 KB (54%) is ticked items, 63 KB (31%) open items and 33 KB preamble. The four files on or near the M5 path are worse:

| File | Bytes | Open | Ticked | Bytes in ticked items |
|---|---|---|---|---|
| `phase-13b-emulated-devices.md` | 47,668 | 0 | 89 | 41,347 (87%) |
| `phase-10-tls-m4.md` | 34,508 | 11 | 55 | 31,326 (91%) |
| `phase-11-http2-http3.md` | 29,094 | 30 | 48 | 17,676 (61%) |
| `phase-13-precision-time.md` | 14,285 | 16 | 19 | 8,517 (60%) |

Item length: 500 items, median 235 characters, 22 over 1,000, 6 over 2,000. The longest are `phase-10:191` (5,644 characters) and `phase-13b:594` (4,863). These are evidence logs written inside a checkbox.

`partial.py` (regex, suspected): 45 of 247 ticked items contain "partial", "untested", "Open:" or "not yet". Sampled, some are a history of a gap later closed, but others are still open under a tick:

- `phase-13b:598`: "Partial for the Pi boards: ..." under `- [x] Each board composition passes`.
- `phase-10`: "partial: the constrained profiles have no TRNG under QEMU".
- `phase-10`: "untested: the AArch64 TLS image".

`plan/rules.md:94` reserves those words for work that is not `implemented`, so a ticked box cannot be trusted without reading its body. `tools/ci.sh status` cannot see this.

Recommendation: a tick line carries the claim and the test name only; evidence goes to the commit message or `plan/history.md`. A residual gap becomes its own unticked sub-item. Move 13b's ticked body to `plan/done/` now and leave a short stub for the M5 declaration.

### 8. `PLAN.md` and `CLAUDE.md` regrew after the 2026-12-11 trim (medium, verified)

See the growth table. `PLAN.md` was cut to 10 KB on 12-11 and is 15.4 KB two days later. 10 of 39 table rows exceed 300 characters. The Status cell, which `PLAN.md:22` limits to "one short sentence", is over 120 characters in 8 rows and 262 at the longest (row 11).

The "Last updated" line is again a changelog: 13 lines, 1,172 characters (`PLAN.md:27-39`). `plan/history.md:7-9` records that the same line once reached 7,269 characters and was moved out on 12-09.

`CLAUDE.md` went from 20,142 bytes after the trim (`plan/upkeep.md:95`) to 24,678. Its "Working practices" section is 8,941 bytes, and "Current state" is one 2,938-byte paragraph that restates the phase structure of `PLAN.md`.

Recommendation: "Last updated" is a date only. "Current state" in `CLAUDE.md` shrinks to three lines and a pointer. Add a size line to the release check for these two files.

### 9. Review and compliance indexes are not kept (medium, verified)

- `plan/reviews/README.md` says "Counted 2026-12-11". 20 of 44 report files have no row (all the Contour and audio reviews, `p10-tls`, `p11-tls-quic-h2`, `p13b-gem-phy`, `p13b-usb-rpi`, `m4-rereview`).
- Its open counts are stale. It shows P13B "14 (phase 13b)" and P13BS "19 (not yet placed)" while phase 13b has no open item, and M4R "11 (not yet placed)" after `a2fa3bfb web-app: fix the M4 review's findings (M4R-1..8, 10, 11)`.
- `research/protocols/compliance/README.md` indexes 38 of 49 matrices. Missing: `rfc4330`, `rfc5280`, `rfc5905`, `rfc7301`, `rfc7541`, `rfc9000`, `rfc9001`, `rfc9002`, `rfc9113`, `rfc9769`, `riff-wave`.
- That README opens with a 30-line paragraph of what building the matrices fixed on 2026-12-07 (lines 21-51); the index table comes after it.
- `plan/adhoc/README.md` does not index three `smartvektor-patents-*` documents that are not self-reviews.

Recommendation: generate both indexes. `compliance.py summary` already walks the directory, and the open-count method in the review README is a script somebody ran once.

### 10. Three status vocabularies for compliance rows (medium, verified)

- `plan/rules.md:94-95`: `implemented`, `partial: <gap>`, `untested`, `deferred (owner, date)`, `not offered`.
- `research/protocols/compliance/README.md:10-18`: `met`, `met (stricter)`, `unmet SHOULD`, `n/a`.
- `tools/compliance/compliance.py:31-33`: `met`, `implemented`, `partial`, `untested`, `deferred`, `not offered`, `unmet`, `deviation`, `n/a`, `not done`.

In use (`matrix.py`): `met` 1,321 rows, `n/a` 96, `not offered` 53, `partial` 28, `deviation` 24, `unmet should` 12, `not done` 8, `untested` 2, `implemented` 0. The word the rules define is the one word never used.

Recommendation: `rules.md` names the tool's list as the vocabulary and says `met` is `implemented`; the compliance README drops its own list.

### 11. README template: the exemplars do not match the template (medium, verified)

`readme.py` over 98 component READMEs; see the adherence table. The core sections are near universal. The two changes the navigability review asked for have stalled exactly where they matter:

- `## Files`: 37 of 98. Of 40 components with more than three headers plus sources, 18 lack it, among them `crypto` (39 files), `async-io` (22), `netstack` (22), `quic` (22), `tls` (15), `http2` (13), `http` (11) and `tcp`. `check_release.py:52-57` exempts 33 names in `FILES_PENDING`.
- Opening: `tcp/README.md` still opens with a 110-word sentence, and `hal/riscv` with one of 165. 6 READMEs have an opening sentence over 60 words.
- The skill says "Copy the shape of `libraries/net/dhcp/README.md`" (line 182) and names `dhcp`, `http` and `virtio` as neighbours (lines 9-10). None of the three has `## Files`. `http` and `virtio` have no "Limits and frames". `dhcp` opens with one 50-word sentence. New READMEs copy an old shape.

Recommendation: rewrite those three first and point the skill at a current one (`hal/ti`, `spi` or `usb` have every section).

### 12. Verification sections are a fifth of all README text (low to medium, verified)

182 KB of 818 KB (22%). Largest: `gpsdo` 10.5 KB (34% of its README), `crypto` 8.9 KB (45%), `rp2350` 8.0 KB, `exfat` 6.7 KB, `tls` 6.7 KB (39%). 59 READMEs mention mutations there.

The sampled sections (crypto, gpsdo) are per-test evidence, not raw mutation logs, and the content is good. The problem is placement: an agent reading a README to learn the API pays for the test inventory. The rule that feeds it differs by document: the skill allows "the commit message or the README's Verification" (line 134), while `vtr-worker.md:36` says "record the mutations in the component's README".

Dated history in READMEs is light: 76 have a date, mostly the benchmark date, and only 6 have five or more (`virtio` 9, `netstack` 8, `http` 7). Review ids appear in 21, concentrated in `crypto` (13).

Recommendation: move Verification to `tests/README.md` per component, or keep it last and cap it; mutation specs go to `tests/mutations.json`, as `tools/audio-artifacts/mutations.json` already does.

### 13. Finding the "why" works by number, but coarsely and one way (medium, verified)

- Code to decision: 262 of 1,147 `.hpp`/`.cpp` files cite a decision number. 67 of 120 READMEs under `libraries`, `hal`, `platforms` and `examples` do. `tcp.hpp` cites 0019, 0022, 0042 and 0027 at the lines they govern.
- The pointer is coarse. Decision 0022 is 320 lines and 24 KB with dozens of sub-decisions and three amendment sections; "decision 0022" does not say which.
- Decision to code: the template has no "Governs" field. 26 of 80 records name no existing repository path, and 14 backticked paths in records are dead (`libraries/hosted/`, `hal/igb`, `libraries/io/exec/`, `libraries/core/stream-filter`).
- 13 records are cited by no source file. 0053 and 0054 (the stream contract) and 0082 to 0085 (audio) are cited by no code and no component README.
- `plan/rules.md:46-49` says READMEs cite the number "without repeating the status". `hal/README.md:40,43`, `platforms/README.md` and the four storage READMEs repeat "proposed".

Recommendation: add "Governs: `<paths>`" to the template and backfill by script from the citations that already exist; number the sub-decisions of 0022 and cite "0022 item 14".

### 14. Compliance matrices are current and navigable one way (positive, verified; one gap)

`matrix.py`: 49 matrices, 1,544 rows, 1,895 quoted test-case names, all present as `TEST_CASE` names in the tree (0 missing). 499 backticked test names were checked; the 21 my regex flagged are generated names (`tls_${t}_test`, `<x>_fuzz_replay`) and exist. The 15 rows sampled from `rfc9293.md`, `rfc8446.md` and `rfc9113.md` all resolve.

- Requirement to test: direct, and `compliance.py show` avoids reading a 30 KB table.
- Requirement to code: the Code column names a function (`tcp: next_output`), not a file. After the split of `tcp.cpp` into three files this still resolves with `rg`.
- Test to requirement: partial. 204 `TEST_CASE` names carry an RFC section; for the rest, search the matrix for the case name.
- Code to requirement: 221 source files mention an RFC number, none a matrix row.

Gap: `plan/rules.md:114` cites "the peer matrix in `research/protocols/peers.md`" as if it existed. It does not; `plan/phase-12c-local-network.md:24` is the open item to create it.

`research/protocols/standards.md` is 89 lines and 28 KB, with a longest line of 1,542 characters. A RIFF/WAVE entry was inserted above the document's own introduction (lines 3-8).

### 15. The research pipeline in the docs is not the one in use (low, verified)

`research/README.md` and `FORMAT.md` describe `R-NNNN` record files and six subdirectories. `research/register.md` has 9 leads, all `lead` since 2026-12-06, and no record file exists. `design/requirements.md` is described as "traceable to research records". What is actually used is `standards.md`, the matrices, the `surveys/` directory and `projects/` (product research for the audio work). An agent following `FORMAT.md` would do work nothing reads.

### 16. Small traps (low, verified)

- `CLAUDE.md`'s preset list omits `linux-fma`, which is in `CMakePresets.json` and which the outer tier runs.
- `libraries/README.md:39` puts fuzz tests in `tests/`; the skill and the tree use `fuzz/`.
- `netstack/CHANGELOG.md` "Unreleased" runs from line 5 to 152 (all of phase 9), while the README says "preview (0.4.0)". The status line understates what the code now does.

## Broken links and paths

Relative links: 795 checked in 525 files, 0 broken (`links.py all`). Anchors: 157 checked, 29 broken (`anchors.py`). Backticked paths in `CLAUDE.md`, the three skills, `vtr-worker.md`, the directory READMEs, `plan/rules.md` and 12 other core documents (`paths2.py`):

| Where | Reference | State |
|---|---|---|
| `PLAN.md:142`, 27 CHANGELOGs, `plan/done/phase-07-multicore-m2.md:270` | `plan/milestones.md#m2-definition` | heading removed in 459d8c76 |
| `plan/rules.md:114` | `research/protocols/peers.md` | never created |
| `tests/README.md:5,37`, `plan/upkeep.md:52` | `examples/web-app/sim.cpp` | now the directory `examples/web-app/sim/` |
| `plan/upkeep.md:39-47` | `tcp_test.cpp`, `ipv6_test.cpp`, `ipv4_test.cpp`, `http2/src/connection.cpp` | split; the named files are gone |
| `hal/README.md:53` | `rpi/`, `esp32/`, `hyperv/` | planned names, never created |
| `research/README.md:14-18` | `hardware/`, `community/`, `failure-patterns/` | planned names, never created |
| `plan/milestones.md:79` | `tools/ci.sh all` | command retired 2026-12-12 |
| 14 paths in 9 decision records | for example `libraries/hosted/`, `hal/igb`, `libraries/io/exec/` | renamed or never created |

`CLAUDE.md`, the three skills and `vtr-worker.md` have no broken path. Every tool, subcommand and flag they name exists (checked against the parsers of `check.py`, `mutate.py`, `probe.py`, `wait.py`, `adhoc.py`, `bump.py`, `footprint.py` and the `case` in `ci.sh`).

## Duplicated rules

| Rule | Places | Divergence |
|---|---|---|
| When a decision is accepted | `design/decisions/README.md:8`; `plan/rules.md:84`; `CLAUDE.md` "Scope belongs to the owner"; `vtr-worker.md:53` | The decisions README says accepted on commit; the other three say proposal until the owner accepts. Result: finding 2. |
| Who declares a phase or milestone | `CLAUDE.md` "Claude declares milestones"; `PLAN.md` Ordering: "a phase is declared done by the owner"; `plan/rules.md` item 7 | Milestone by Claude, phase by owner; never stated side by side. |
| Where OS headers and inline assembly may appear | `CLAUDE.md` (hal, platforms); skill line 34 (hal, platforms); `hal/README.md:11` (hal, platforms, examples); `design/dependency-rules.md:20` (hal, platforms, tools) | Three lists. `check_deps.py:78` exempts hal, platforms and tools. |
| Kind dependency table | `design/dependency-rules.md:16`; `tools/check-deps/rules.json` | The document says `machine` may depend on portable and machine; the JSON also allows `driver`. |
| Named dependency rules | `CLAUDE.md`; `design/dependency-rules.md:26-30`; `rules.json` | The document lists 3 rules, and its `http` rule omits `tls`. The JSON has 13 (http2, quic, tls, gpio, spi, i2c, i2s, pwm, xhci). |
| Compliance status words | `plan/rules.md:94`; compliance README; `compliance.py:31` | Three vocabularies (finding 10). |
| Decision status not repeated outside record and index | `plan/rules.md:46-49` | Broken by `hal/README.md`, `platforms/README.md` and four storage READMEs. |
| Fuzz every parser | `CLAUDE.md` ("network, device or file"); `vtr-worker.md:37` (adds "firmware"); skill line 121; `plan/rules.md:38` | Scope wording differs; same intent. |
| Failures are not timeouts | `CLAUDE.md`; skill lines 68-72; `plan/rules.md` item 3; `vtr-worker.md:39` | Only the worker file names the API (`io::backoff_until`, not `io::pause_until`). |
| Where mutations are recorded | skill line 134 (commit message or README); `vtr-worker.md:36` (README) | The worker rule grows READMEs (finding 12). |
| Who edits `PLAN.md` | `CLAUDE.md` and skill lines 194-195 (same commit as the work); `vtr-worker.md:50` (never); ad-hoc rule (never while open) | Consistent as stated exceptions, but the skill, which workers are told to follow, has no exception. |
| Large test files | `plan/rules.md:51-56` (split them); `tests/README.md:36` (not split) | Contradiction. |
| Gate contents | `CLAUDE.md` "Done means gated"; skill lines 150-165; `tools/README.md` | The skill adds the qemu-aarch64 link probe. |
| Area list | `CLAUDE.md`, skill, `libraries/README.md`, registry (8 each); `README.md:69` (6) | `README.md` is stale. The skill (line 52) admits the list lives in four places. |
| Library layout | `CLAUDE.md`; `libraries/README.md:32-42`; skill line 35 | `fuzz/` is missing from the first two. |
| Test tiers | `CLAUDE.md`; `tools/README.md`; `README.md`; `vtr-worker.md` | Consistent. |
| README sections | skill section 5; `check_release.py` docstring; `upkeep.md` | Consistent, but the exemplars do not follow them (finding 11). |

Which document wins is stated in only three places: decisions over `architecture.md`; `PLAN.md` for scope and ordering; the record and the index for a decision's status. There is no order among `CLAUDE.md`, the skills, `vtr-worker.md`, `plan/rules.md` and the directory READMEs. Where a JSON file is the checked form (`rules.json`, `registry.json`, `exceptions.json`), the prose copy is the one that drifted every time.

## Growth curves

Bytes at the last commit of each day (`growth.sh`: `git log --follow` and `git show <rev>:<file> | wc -c`).

| Document | 12-06 | 12-07 | 12-09 | 12-11 | 12-12 | 12-13 | Commits | Shape |
|---|---|---|---|---|---|---|---|---|
| `CLAUDE.md` | 8,586 | 15,387 | 20,963 | 22,823 | 23,391 | 24,678 | 48 | grows about 1 KB a day; trimmed to 20,142 on 12-11 and back within hours |
| `PLAN.md` | 30,627 | 8,646 | 9,017 | 10,070 | 12,377 | 15,385 | 111 | cut twice (12-07, 12-09), regrowing 2 to 3 KB a day |
| `plan/history.md` | | | 14,206 | 18,508 | 19,706 | 22,619 | 24 | append-only by design |
| `plan/rules.md` | | 4,568 | 4,870 | 7,119 | 8,594 | 8,594 | 7 | slow |
| new-library skill | | 7,580 | 11,943 | 12,356 | 13,985 | 13,985 | 19 | each review adds a checklist |
| `phase-13b` | | | 10,420 | 19,245 | 35,422 | 47,676 | 28 | 12 KB a day, all of it done narrative |
| `phase-10` | | 1,013 | | 14,045 | 28,500 | 34,508 | 47 | same |
| `phase-11` | | 881 | 10,137 | 14,203 | 28,722 | 29,095 | 14 | same |
| `plan/milestones.md` | | 7,718 | 11,310 | 14,444 | 18,330 | 20,584 | 18 | a declaration narrative per milestone |
| decisions index | 2,629 | 2,928 | 4,792 | 8,925 | 9,050 | 9,910 | 68 | a row per record; fine |
| `standards.md` | 4,100 | 8,195 | 10,703 | 26,475 | 23,688 | 28,452 | 42 | rows of up to 1,542 characters |
| `libraries/README.md` | 2,892 | 2,990 | 4,825 | 8,280 | 8,527 | 9,586 | 43 | area cells become paragraphs |
| `tcp/README.md` | | | 7,278 | 20,181 | 20,527 | 20,527 | 31 | tripled in phase 9 |
| `netstack/README.md` | | | 10,348 | 27,317 | 28,146 | 28,146 | 50 | same |

Unbounded by construction: the phase files of active phases, `milestones.md`, `PLAN.md`'s "Last updated", `standards.md` rows, `libraries/README.md` area cells, README Verification sections and the "Unreleased" section of CHANGELOGs.

Totals: Markdown is 4.48 MB in 525 files. `plan/reviews/` is 845 KB, the compliance directory 578 KB, `design/decisions/` 481 KB, component READMEs 818 KB, CHANGELOGs 193 KB, `plan/adhoc/` 285 KB, `plan/done/` 168 KB.

## Reading cost of three tasks

Documents that `CLAUDE.md`, `vtr-worker.md` and the skills tell an agent to read before starting, plus the READMEs and decisions those cite. Sizes from `wc -lc`.

| Task | Documents | Lines | Bytes |
|---|---|---|---|
| A. Driver for a new SPI sensor | `CLAUDE.md`, `vtr-worker.md`, `plan/rules.md`, `phase-13f`, new-library skill, `libraries/README.md`, `hal/README.md`, decisions 0010, 0025, 0036, 0088, `dependency-rules.md`, READMEs of `spi`, `serial-bus`, `hal/ti`, `hal/virtio` and `dhcp` (the skill's neighbour and shape), adversarial-review skill, decisions index, `PLAN.md` | 2,699 | 187,955 |
| B. Fix a TCP retransmission bug | `CLAUDE.md`, `plan/rules.md`, debug-network skill, `tcp` README and CHANGELOG, `netstack` README, decisions 0019, 0022, 0042, matrices `rfc6298`, `rfc9293`, `rfc8985`, `rfc5681` | 2,118 | 186,628 |
| C. New board composition of the web app | `CLAUDE.md`, `vtr-worker.md`, `plan/rules.md`, `phase-13b`, `milestones.md`, new-library skill, `platforms/README.md`, READMEs of `rpi-3b`, `aarch64-kernel` and `examples/web-app` (31 KB), `toolchains.md`, decisions 0049, 0050, 0059, 0070, `hal/README.md`, both other skills | 3,044 | 213,337 |

At about four bytes per token this is 47,000 to 53,000 tokens before a source file is opened. The whole TCP library (`src` plus `include`) is 143,842 bytes. The cost is not proportionate for task B, and for A and C it is dominated by documents that are mostly not about the task:

- **A:** `hal/virtio/README.md` (22.9 KB) is read as a "neighbour" for an SPI part. `hal/ti` (6.6 KB) is the true neighbour. Decision 0036 (9.8 KB) is the AArch64 platform decision; one section applies.
- **B:** decision 0022 (24 KB) for the two lines about RTO bounds. The matrices are 50 KB when `compliance.py show 6298 retrans` returns the rows. The `netstack` README is 28 KB for what a `## Files` section would say in ten lines.
- **C:** `phase-13b` (47.7 KB) has no open item. What the agent needs is "how the Pi 3B composition was built", which is `platforms/rpi-3b/README.md`.

What to cut or make lookup-only:

1. Mark documents as *lookup* in `CLAUDE.md`: matrices (through `compliance.py show`), decisions (the cited section), `history.md`, `done/`, `reviews/`. Say so explicitly; today "read the decision records and READMEs it cites" (`vtr-worker.md:13`) has no bound.
2. Per-kind exemplars in the skill: a small driver (`hal/ti`), a protocol (`dhcp`), a board (`platforms/rpi-3b`), each with a current README.
3. A `## Files` section in the eight big READMEs replaces reading them.
4. Split `CLAUDE.md` "Working practices" (8.9 KB) into always-needed lines and a skill for the rest (measuring, soak, long jobs, the tier descriptions that `tools/README.md` repeats).

## README adherence

98 component READMEs (`readme.py`).

| Measure | Result |
|---|---|
| Status line; version equal in CMake, README and CHANGELOG | 106 of 106 (components and platforms; `ver.py`) |
| `Verification` | 98 of 98 |
| `Not supported` | 98 of 98 |
| Ownership heading (any wording) | 98 of 98, under 6 different titles |
| `Known hazards` | 96 of 98 (missing: `block`, `partition`) |
| `Limits and frames` or `Limits` | 82 of 98 (missing: `tcp`, `netstack`, `http`, `virtio`, `uring`, `sync`, `pools`, `simulation`, `partition`, `aarch64`, `arm`, `bcm2835`, `cortex_m`, `riscv`, `rp2350`, `x86_64`) |
| `Benchmarks` or `Performance` | 84 of 98 (missing: the 11 audio components, `nvme`, `tls`, `tls-stream`) |
| `Files` | 37 of 98; 18 of the 40 with more than three files lack it |
| `Files` section naming a file that does not exist, or omitting one | 0 (2 flagged by script, both false) |
| Distinct second-level headings | 69 |
| Size | min 1.8 KB, median 6.6 KB, upper quartile 10.5 KB, 90th percentile 17.3 KB, max 30.8 KB; 26 over 10 KB, 6 over 20 KB |
| Longest | `gpsdo` 30.8 KB, `netstack` 28.1, `http` 24.0, `virtio` 22.9, `tcp` 20.5, `rp2350` 20.3, `crypto` 19.8 |
| Longest opening sentence | median 25 words; over 60 in 6: `riscv` 165, `tcp` 110, `dns` 86, `machine` 82, `cortex_m` 76, `core-cache` 61 |
| Dated text | 76 contain a date; 5 or more in 6 (`virtio` 9, `netstack` 8, `http` 7, `uring` 6, `tcp` 6, `sync` 5) |
| Review ids | 21 contain one; 5 or more in 3 (`crypto` 13, `x509-crypto` 6, `x509` 5) |
| Verification length | median 1.2 KB, 90th percentile 4.3 KB, max 10.5 KB (`gpsdo`); 22% of all README bytes |
| CHANGELOG | median 1.1 KB; largest `netstack` 17.1 KB, `tcp` 10.3, `http` 9.7 |

## Recommendations

In order of value for effort.

1. **Fix the five verified falsehoods today.** Tick the split sub-items in `upkeep.md`; delete "Large test files" from `tests/README.md`; restore `## M2 definition` and add M5 to `milestones.md`; add `dhcp6`, `dns`, `lan95xx`, `sdhci`, `rp2350-gpsdo-hat` and `https` to their tables; rewrite the status block and layout line of `README.md`.
2. **Generate what is an index.** The area and backend tables from `registry.json`, the compliance index from the directory, the review index and open counts from the script that produced them once. Add each to `ci.sh deps` as a check so that drift fails.
3. **One home per rule, and say which wins.** Add a precedence line to `CLAUDE.md`: checked JSON, then `plan/rules.md`, then `CLAUDE.md`, then skills, then directory READMEs. Turn `design/dependency-rules.md` into a description that points at `rules.json` for the lists. Remove the acceptance sentence from the decisions README. Give the three compliance vocabularies one list.
4. **Settle the 40 proposed decisions**, and add a "Governs:" field to the template.
5. **Head `architecture.md` with a section-by-section status table**; replace sections 16, 18 and 19 with pointers.
6. **Bound the plan files.** A tick line is a claim and a test name. Gaps become sub-items. A phase whose items are complete moves its ticked body to `plan/done/`. "Last updated" is a date.
7. **Finish `## Files` and the short opening for the eight largest READMEs**, and repoint the skill's exemplars at READMEs that follow the template.
8. **Mark lookup-only documents** in `CLAUDE.md` and `vtr-worker.md`, with the tool that queries each.
9. **Remove phase numbers and "Planned" tables from directory READMEs.**
10. **Delete or rewrite `research/README.md`, `FORMAT.md` and `register.md`** to describe what the directory holds now.
