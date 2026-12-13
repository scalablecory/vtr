# 12. Recommendations, in order

Every recommendation of chapters 3 to 11 and 13, as one backlog. Each finding's
recommendation paragraph names the items here that carry it, and each item names its
findings, so the two can be checked against each other. Nothing here has been done:
this branch changes no code, tool, rule or skill. Scope belongs to the owner, so these
are proposals.

Sizes: **S** is under an hour of agent work, **M** a session, **L** more than one
session or a design decision.

## How the recommendations fit together

The backlog is five groups that depend on each other in one direction:

1. **A. Make what is written true.** False text is the one thing the evidence says
   actively harms, and most of it is cheap to fix.
2. **B. Move facts into the checked set.** This is what stops A from recurring. A
   check lands *after* the A item that clears its backlog, or as a ratchet over it.
3. **C. Restructure the instructions**, so that each rule has one home and a stated
   enforcement. The rule text lives in group C; the check that holds it is in group B;
   the existing code is brought into line by group D.
4. **D. Structural code work**, by the hazard each item removes, as upkeep between
   phase items. A ratchet from group B holds the line until its D item is done, so
   nothing in D is urgent for the sake of the rule.
5. **E. Keep measuring**, so that the next review is a diff and the effect of C can be
   seen.

Three conventions hold across the groups:

- **One home per rule.** A rule is written in one file (chapter 9, R-2 gives the
  table). Skills, the worker brief and READMEs link to it.
- **Enforced, ratcheted or advice.** "Enforced" means a check with no exception list.
  "Ratcheted" means today's violations are recorded, the record may only shrink, and a
  new violation fails. Everything else is advice and is not claimed to hold.
- **Generate lists, write explanations.** An index of what exists is generated. A
  short explanation of how parts fit is written by hand and kept to a screen.

Groups A, B, C and E need no build, with two exceptions marked below, and can run
beside the M5 work without competing for the machine.

## A. Make what is written true

| # | Action | Findings | Size |
|---|---|---|---|
| A1 | Fix the verified falsehoods in the plan and index documents: tick the six finished splits in `plan/upkeep.md`; delete "Large test files" from `tests/README.md`; restore `## M2 definition`, add M5 and fix `ci.sh all` in `plan/milestones.md`; add `dhcp6`, `dns`, `lan95xx`, `sdhci`, `rp2350-gpsdo-hat` and `examples/https` to their tables; fix `README.md`'s status and area list; add `linux-fma` to `CLAUDE.md`'s preset list; remove the `peers.md` citation from `plan/rules.md` | AW-1, AW-37, AW-40 | S |
| A2 | Fix the 81 wrong comments and README lines listed under "Wrong or stale comments and docs" in the area notes, one area per commit. Each needs the code read to decide which side is right: where the comment states the intent and the code differs, it becomes a code finding. Comments only, so the inner tier per component is enough | AW-11 | M |
| A3 | Move the four comments stranded above the wrong declaration, and scan for the rest | AW-12 | S |
| A4 | The owner settles the 40 `proposed` decisions (accept in bulk, or name the ones in doubt). One definition of acceptance, in `plan/rules.md`; the decisions README points to it. The lead's end-of-session report lists the records it added | AW-34 | S for the owner |
| A5 | Decide the open correctness questions the review surfaced and did not verify, each with a test or a decision record: the AArch64 DMA-barrier idiom (gem against xhci, nvme, e1000, virtio); the missing ECM transmit deadline in `lan95xx`; exfat's bounds check absent from fat. Needs builds | AW-17, AW-18 | M |
| A6 | Head `design/architecture.md` with a per-section status table and replace sections 16, 18 and 19 with pointers | AW-35 | S |
| A7 | Convert "partial" and "untested" text under ticked plan items into unticked sub-items, or delete it where the gap is closed. Move `phase-13b`'s ticked body to `plan/done/`, leaving a stub | AW-37 | M |
| A8 | Rewrite `research/README.md` and `FORMAT.md` to describe what the directory holds; remove phase numbers and "Planned" tables from directory READMEs; make `PLAN.md`'s "Last updated" a date | AW-1, AW-38, AW-40 | S |

Suggested home: A1, A3, A6 and A8 as one ad-hoc clean-up branch now. A2 and A7 in
`plan/upkeep.md`. A4 is the owner's. A5 goes into the next phase's plan as review
findings, by the standing rule.

## B. Move facts into the checked set

Each check's failure message carries its remedy and an example path (B17). "Runs in"
says where it fails: `lint` is `tools/check.py lint`, which `gate` runs per component;
`release` is `check_release.py`, which `gate` and `ci.sh release` run; `deps` is
`tools/ci.sh deps`, whole tree, in the outer tier.

| # | Check | State | Runs in | Findings | Size |
|---|---|---|---|---|---|
| B1 | Every component directory has a row in its parent README | enforced | deps | AW-1 | S |
| B2 | `## Files` matches the directory in both directions, `detail/` and `src/` included; `FILES_PENDING` may only shrink and has an end date | ratcheted | release | AW-2, AW-28 | S |
| B3 | Size limits fail for a file or function not on the exception list; a listed entry may not grow | ratcheted | lint | AW-19, AW-28 | S |
| B4 | No review id, phase number or date in a comment or a test name (decision numbers and RFC sections allowed) | ratcheted; 447 comments and 23 names today | lint | AW-11, AW-13, AW-27, AW-30 | S |
| B5 | In a component README: backticked identifiers, paths and test names resolve; a `Names:` line is present; its compliance matrices are linked | enforced, after A2 | release | AW-6, AW-8, AW-11 | M |
| B6 | Anchors resolve (the link check covers files but not headings: 29 are broken) | enforced, after A1 | deps | AW-40 | S |
| B7 | A ticked plan item contains no `partial:` or `untested` | enforced, after A7 | deps | AW-37 | S |
| B8 | `check-deps` refuses an include path into another component's `tests/`, `examples/`, `fuzz/` or `detail/` | ratcheted | deps | AW-4, AW-24, AW-42 | S |
| B9 | Every public header opens with a comment and every public type with a body has a line; coverage of public functions is reported per component | ratcheted | lint | AW-9, AW-16 | M (promote the scan, E1) |
| B10 | Generate the indexes that list files: the component rows of the area and backend tables (from the registry and a `Summary:` line per README), the decisions index with its `proposed` queue, the review index with open counts, the compliance index. The root `CMakeLists.txt` adds components from the registry | generated; `deps` fails when stale | deps | AW-1, AW-32, AW-34, AW-40 | M |
| B11 | Byte budget for `CLAUDE.md`, `PLAN.md` and each skill | enforced, after C2 sets the sizes | deps | AW-38 | S |
| B12 | Upkeep reports, not gates: a `struct` name defined in three or more components' test directories; public functions with no caller outside their own tests; cross-component clones | report | the upkeep pass | AW-26, AW-29 | S |
| B13 | A `PostToolUse` hook on Edit and Write runs B3, B4, B14 and B16 on the edited file and prints at most three lines | hook | at the edit | AW-12, AW-13, AW-28 | M |
| B14 | A public header over about 400 lines with more than half its lines in function bodies fails unless listed; a listed one may not grow | ratcheted | lint | AW-19, AW-42 | S |
| B15 | Names and outputs: clang-tidy's `readability-identifier-length` for parameters and members and `readability-non-const-parameter`; a text scan for a one-letter local in use past thirty lines and for out-parameters not named `out`. The tidy options need a tidy run to size the backlog | ratcheted | lint | AW-43, AW-44 | M |
| B16 | A comment block that begins with a third-person verb directly above `using`, `struct`, `enum` or `concept` | enforced, after A3 | lint | AW-12 | S |
| B17 | Every existing check's failure message gains its remedy and an example path (chapter 9, R-4 drafts five); new checks are written that way | | | AW-33 | S |
| B18 | Convention scans: a test file is named for its component; README second-level headings come from the fixed set; a config struct has a `valid()` beside it | ratcheted | lint, release | AW-25 | S |

Suggested home: one ad-hoc branch, `workability-checks`, after A1. B1 to B4, B6 to B8,
B14 and B16 to B18 are a session; B5, B9, B10, B13 and B15 a second.

## C. Restructure the instructions

| # | Action | Reference | Findings | Size |
|---|---|---|---|---|
| C1 | Sort every rule into enforced, ratcheted or advice; delete the prose rules the transcripts show are not followed, or give them a tool | R-1 | AW-28, AW-36 | S |
| C2 | Cut root `CLAUDE.md` to a map of about 120 lines; move scoped rules to ten `.claude/rules/*.md` files with `paths:`; state which document wins; mark lookup-only documents; replace the prose copies of checked lists with pointers | R-2 | AW-3, AW-4, AW-7, AW-8, AW-19, AW-20, AW-22, AW-23, AW-24, AW-26, AW-30, AW-32, AW-36, AW-38, AW-39, AW-42 | M |
| C3 | Adopt the code rule as `.claude/rules/code.md`: comments, names, outputs, constants and limits | R-3 | AW-9, AW-10, AW-12, AW-13, AW-14, AW-15, AW-31, AW-43, AW-44 | S |
| C4 | `new-library` skill: one current exemplar per kind, each passing every check; domain checklists and the conventions table as reference files; the two added steps; the README template; links to the rule files instead of restating them | R-6 | AW-5, AW-17, AW-20, AW-25, AW-27, AW-39 | M |
| C5 | `vtr-worker.md`: Read-before-Edit first; bounded reading and the outline command; mutations to `tests/mutations.json`; report what was copied, which index files were edited, which decisions were added and which upkeep items were completed; the brief names the sibling workers | R-9 | AW-17, AW-26, AW-27, AW-34, AW-39 | S |
| C6 | `adversarial-review` skill: the five added close-out questions | R-7 | AW-8, AW-10, AW-11, AW-18 | S |
| C7 | Five new skills: `upkeep`, `merge-worker`, `add-board`, `session-review`, `measure` | R-8; chapter 10 | AW-17, AW-28 | M |
| C8 | `plan/rules.md`: deletion is part of "implemented"; a tick is a claim and a test name, a gap is an unticked sub-item, a finished phase's body moves to `plan/done/`; the commit that adds a second implementation of a concept updates the concept's header and contract suite; one status vocabulary (the tool's); "the code and the README describe what is"; no compatibility layer before 1.0 without a named consumer; one policy each for exhaustion and for a timer that cannot be armed | chapter 10; R-11 | AW-18, AW-25, AW-27, AW-29, AW-36, AW-37 | S |
| C9 | `tools/wait.py` caps its wait below the Bash limit and exits 0 with "still waiting" | R-5 | chapter 8, 8.4 | S |
| C10 | Memory: rewrite `owner-delegations.md` as current rules; resolve the conflict with `plan/adhoc/README.md`; amend `CLAUDE.md` so that a direction binding every session also goes into `plan/rules.md` | R-10 | Q13 | S, partly on the owner's machine |
| C11 | Write the short `ARCHITECTURE.md`: the core concepts, how the layers and build shapes fit, the absences; it links to the invariants in `CLAUDE.md` and does not restate them | chapter 7 | AW-35 | M |
| C12 | Hand-written maps: the web-app build table with its variant macros; the device-to-component index and the "which SPI and I2C abstraction" paragraph in `hal/README.md`; a README per area (first `libraries/media`); a "names that differ" table and "area is a topic, not a layer" in `libraries/README.md`; `cmake/README.md` as a reference; `tools/test-runner/README.md` | chapter 3 | AW-3, AW-5, AW-6, AW-7, AW-21, AW-22 | M |
| C13 | `tools/check.py outline <component> [header]`: a header's declarations with their comments, bodies elided, taken from the compiler's view of the file | chapter 13 | AW-9, AW-39, AW-42 | M |
| C14 | Decision template gains "Governs: `<paths>`", backfilled by script from existing citations; the sub-decisions of long records are numbered so code can cite "0022 item 14" | chapter 7 | AW-41 | S |
| C15 | Small corrections: phase numbers out of `CLAUDE.md`'s invariants; the command table first in `tools/README.md` | R-11 | AW-36 | S |

C1 and C2 change how every session works, so they are the owner's to approve, and they
should be measured (E2) rather than assumed. Order inside the group: C1 and C2 first,
because C3 to C5 write into the files C2 creates; B11's budgets are set from C2's
result.

## D. Structural code work

Ordered by the hazard each removes. Every item is a refactor with the gates run, done
as pure moves where possible, and belongs in `plan/upkeep.md`. D1 and D2 are comments
only and should not wait for the rest. D3 to D9 change published headers of preview
libraries, so each needs its CHANGELOG entry and the owner's agreement on timing
against the M5 path.

| # | Action | Findings | Size |
|---|---|---|---|
| D1 | Place "mirrored in `<path>`: change both" comments at every forked block of AW-17 and at both ends of each must-match pair of AW-14; add a `static_assert` or a content-comparing test where one is possible | AW-14, AW-17 | S |
| D2 | Write the thirteen unwritten contracts where they are used; where one can be code, make it code (`touched(c)` in netstack, a `wet_stage` concept, a `static_assert` over the TLS extension codes) | AW-10 | M |
| D3 | `fat` and `exfat`: extract `sector_cache` and the shared value types; split both headers by the header rule, writing each declaration's contract and fixing names in the same change | AW-17, AW-19, AW-42, AW-44 | L |
| D4 | Revise `usb/host.hpp` for two controllers; add the abandonment case to the stream, datagram and packet contract suites | AW-18 | M |
| D5 | Shared test helpers in searchable places (`run_until`, `host_dma`, the frame allocator, timer fakes, the report printer); replace the splitmix copies with `random::seeded_source`; move fakes used across components to `include/vtr/<name>/testing/` and declare the dependency | AW-4, AW-24, AW-26 | M |
| D6 | One address-family-parameterized listener and cookie path in netstack; family-neutral transport codecs; one offload-header helper for `uring/tap` and `virtio/net` | AW-17, AW-18 | L |
| D7 | Header splits by the header rule, largest first after D3: `xhci`, `mdns/responder` (its non-template code to `src/`), `http/pipeline`, `virtio/net`, then the rest of the B14 list. Separately, `class stack`: group members by protocol under comments naming their `stack_*.cpp`, comment each IPv4 method, move per-protocol state into member structs | AW-9, AW-19, AW-42, AW-44 | L |
| D8 | Compositions: a `native_composition` class for every board, generalizing `rpi_app.hpp`; no macro changes a constant in a shared header; per-NIC headers for `uefi.cpp`; board CMake in `platforms/<board>/`, with `rp2350-gpsdo-hat`'s application code under `examples/` | AW-4, AW-17, AW-22 | L |
| D9 | A USB bulk packet-device core shared by `ecm_device` and `lan95xx`, framing as a policy | AW-17 | M |
| D10 | Resolve each "two components, one job" row: merge, or one sentence in both file headers saying which is used where | AW-21 | S to M each |
| D11 | Comments by the code rule for the eleven audio libraries and the lowest-coverage components (`e1000`, `simulation`, `pools`, `dwc2`, `wide`, `uring`, `coro`), and for `quic/connection.hpp` and `tls::detail::core` | AW-9, AW-16 | M |
| D12 | Convention pass, cheap renames only: `statistics()` to `stats()`, `buffer_pool_stats`, `peer_mss`, the `test.cpp` and `bench.cpp` file names, `argparse` in the test drivers | AW-5, AW-25 | M |
| D13 | Remove the dead items, `HOSTED_ONLY` and the pre-release compatibility shims | AW-7, AW-29 | S |
| D14 | Limits refuse instead of truncating: the mdns hostname, `max_fields`, `monitor_config::recover`, the TLS extension bitmap, `dhcp::build` | AW-31 | M |
| D15 | Mark internals (`// For X only.`); move `tls::detail::core`'s public surface out of `namespace detail` | AW-23 | S |
| D16 | Name the constants of AW-15: `contour/model.hpp`, the dB literals, gpsdo's covariance resets, DHCP option codes, QUIC header bits, `max_spki` | AW-15 | M |
| D17 | Write the 19 missing `## Files` sections, largest components first | AW-2 | M |
| D18 | The smaller forks: gem and e1000, `i2c` and `spi` simulators and contract suites, the `mps2-an505` and `riscv32-virt` runtime and demo, the two `console_hold` copies | AW-17 | M |
| D19 | Rewrite the 33 boolean scenarios of `mdns_test.cpp` to record and check fields | AW-30 | M |
| D20 | READMEs: replace restated API lists with pointers to headers; move Verification evidence to `tests/README.md` and mutation specs to `tests/mutations.json`, leaving a summary; rewrite the opening of the six with a first sentence over 60 words | AW-11, AW-27 | M |
| D21 | Re-point the sixteen `rfc9293.md` rows that cite `next_output` at the functions that now hold each rule | AW-8 | S |
| D22 | Compile `allocators/pool.hpp`'s freestanding shape in a preset the inner tier builds | AW-22 | S |

## E. Keep measuring

| # | Action | Reference | Size |
|---|---|---|---|
| E1 | Promote three scratch scans to `tools/`: public-API comment coverage (it becomes B9), cross-component clones (B12), document growth | chapter 2, 2.7 | M |
| E2 | Record four session numbers at each milestone, for leads and sub-agents: calls before the first edit, searches per session, text read per session, tool error rate. Take them before and after C2 | chapter 8, 8.6 | S each time |
| E3 | Run the `upkeep` pass after each batch of merges and record its scan counts as a trend | chapter 10 | recurring |
| E4 | Housekeeping outside the repository: 82 merged branches, 24 worktrees, 21 GB under `.claude/worktrees` | Q13 | S, needs the owner's go-ahead (deletion) |
| E5 | Repeat this review's scorecard at M5 | [README](README.md#scorecard) | S |

## If only five things are done

1. **A1 and A4**: the falsehoods and the forty decisions. An hour, and an agent can
   trust the plan again.
2. **B1, B3 and B4**: one check and two ratchets that stop the three fastest-growing
   kinds of drift (missing index rows, oversized files, review ids in code).
3. **C2 with E2**: the instruction restructure, measured.
4. **D1, D2 and C13**: the mirrored-code pointers, the unwritten contracts and the
   outline command. Comments and one tool, and they remove the hazards that produce
   wrong changes.
5. **C7's `upkeep` skill and E3**: a standing clean-up pass, so that this list does not
   need writing again.
