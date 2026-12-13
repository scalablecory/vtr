# 12. Recommendations, in order

Every recommendation in chapters 3 to 11, as one backlog. Nothing here has been done:
this branch changes no code, tool, rule or skill. Scope belongs to the owner, so these
are proposals; a suggested home is given for each group.

Sizes: **S** is under an hour of agent work, **M** a session, **L** more than one
session or a design decision. "Build" says whether the change needs the gates run
(code changes) or is text and scripts only.

## The order, and why

1. **A. Make what is written true** first, because false text is the one thing the
   evidence says actively harms, and most of it is cheap.
2. **B. Move facts into the checked set** next, because it stops A from recurring.
3. **C. Restructure the instructions** before more rules are added to them.
4. **D. Structural code work**, by risk, as upkeep between phase items.
5. **E. Keep measuring**, so the next review is a diff.

Groups A to C and E touch no library code and can run beside the M5 work without
competing for the build machine.

## A. Make what is written true

| # | Action | Findings | Size | Build |
|---|---|---|---|---|
| A1 | Fix the verified falsehoods in the plan and index documents: tick the six finished splits in `plan/upkeep.md`; delete "Large test files" from `tests/README.md`; restore `## M2 definition`, add M5, fix `ci.sh all` in `plan/milestones.md`; add `dhcp6`, `dns`, `lan95xx`, `sdhci`, `rp2350-gpsdo-hat`, `examples/https` to their tables; fix `README.md`'s status and area list; `linux-fma` in `CLAUDE.md`; `peers.md` in `plan/rules.md` | AW-1, AW-37, AW-40 | S | no |
| A2 | Fix the 81 wrong comments and README lines tabulated in chapter 4 and the area notes. One commit per area. Each needs the code read to decide which side is right: where the comment states the intent and the code differs, it is a code finding (see A5) | AW-11 | M | comments only; inner tier per component |
| A3 | Move the comments stranded above the wrong declaration (four verified in one slice; scan for the rest) | AW-12 | S | no |
| A4 | The owner settles the 40 `proposed` decisions (accept in bulk, or name the ones in doubt), and one definition of acceptance replaces the three | AW-34 | S for the owner | no |
| A5 | Decide the open correctness questions the review surfaced but did not verify: the AArch64 DMA-barrier idiom (gem against xhci, nvme, e1000, virtio); the missing ECM transmit deadline in `lan95xx`; exfat's bounds check absent from fat; `exec::drain`'s scope; the contract suites' missing abandonment case | AW-17, AW-18 | M | yes |
| A6 | Head `design/architecture.md` with a per-section status table and replace sections 16, 18 and 19 with pointers | AW-35 | S | no |
| A7 | Convert "partial" and "untested" text under ticked plan items into unticked sub-items, or delete it where the gap is closed | AW-37 | M | no |
| A8 | Rewrite `research/README.md` and `FORMAT.md` to describe what the directory holds; remove phase numbers and "Planned" tables from directory READMEs | AW-40 | S | no |

Suggested home: A1, A3, A6 and A8 as one ad-hoc clean-up branch now. A2 and A7 in
`plan/upkeep.md`. A4 is the owner's. A5 goes into the next phase's plan as review
findings, by the standing rule.

## B. Move facts into the checked set

All are text scans, run in seconds, and belong in `tools/ci.sh deps` or `check.py lint`.
Each failure message carries its remedy (R-4).

| # | Check | State | Findings | Size |
|---|---|---|---|---|
| B1 | Every component directory has a row in its parent README; or generate the area and backend tables from `registry.json` plus one `Summary:` line per README | enforced | AW-1 | S (check) or M (generate) |
| B2 | `## Files` matches the directory in both directions; `FILES_PENDING` entries get an end date | ratcheted | AW-2 | S |
| B3 | Size limits fail for a file not on the exception list; a listed entry may not grow | ratcheted | AW-28 | S |
| B4 | No review id, phase number or date in a comment or a test name (decision numbers and RFC sections allowed) | ratcheted; 447 comments and 23 names today | AW-13, AW-30 | S |
| B5 | Backticked identifiers, paths and test names in READMEs resolve | enforced after A2 | AW-11 | M |
| B6 | Anchors resolve (the link check covers files but not headings: 29 broken) | enforced | AW-40 | S |
| B7 | A ticked plan item contains no `partial:` or `untested` | enforced after A7 | AW-37 | S |
| B8 | No include path into another component's `tests/`, `examples/` or `fuzz/` | ratcheted | AW-4, AW-24 | S |
| B9 | Every public header opens with a comment; a new public type with a body has one; per-component coverage is reported | enforced for new, reported for old | AW-9, AW-16 | M (promote the scan to `tools/`) |
| B10 | Generate the review index (with open counts) and the compliance index | generated | AW-40 | M |
| B11 | Byte budget for `CLAUDE.md`, `PLAN.md` and each skill | enforced | AW-38 | S |
| B12 | The same `struct` name defined in three or more components' test directories is reported | report | AW-26 | S |
| B13 | A `PostToolUse` hook runs B3, B4 and the stranded-comment check on the edited file | hook | R-5 | M |
| B14 | A public header over about 400 lines with more than half its lines in function bodies fails unless listed, and a listed one may not grow; `check-deps` refuses an include of another component's `detail/` | ratcheted | AW-42 | S |

Suggested home: one ad-hoc branch, `workability-checks`, after A1. B1 to B4, B6 to B8
and B11 are a session.

## C. Restructure the instructions

| # | Action | Reference | Size |
|---|---|---|---|
| C1 | Sort every rule into enforced, ratcheted or advice; delete prose rules the transcripts show are not followed, or give them a tool | R-1 | S |
| C2 | Cut root `CLAUDE.md` to a map of about 120 lines; move scoped rules to `.claude/rules/*.md` with `paths:`; state which document wins; mark lookup-only documents | R-2; AW-36, AW-39 | M |
| C3 | Adopt the comment rule | R-3; chapter 4, 4.3 | S |
| C4 | `new-library` skill: current exemplars per kind, split out the domain checklists, conventions table, structural rules, test-helper list, README template with a bounded Verification | R-6; AW-20, AW-25, AW-27 | M |
| C5 | `vtr-worker.md`: Read-before-Edit first; bounded reading; mutations to `tests/mutations.json`; report what was copied, which index files were edited and which upkeep items were completed; brief names the sibling workers | R-9 | S |
| C6 | `adversarial-review` skill: the five added close-out questions | R-7 | S |
| C7 | New skills: `upkeep`, `merge-worker`, `add-board`, `session-review` | R-8; chapter 10 | M |
| C8 | `plan/rules.md`: deletion is part of "implemented"; a tick is a claim and a test name; the second implementation of a concept updates the concept; one status vocabulary (the tool's) | chapter 10; AW-18, AW-36, AW-37 | S |
| C9 | Fix `tools/wait.py`'s timeout behaviour | R-5 | S |
| C10 | Memory: rewrite `owner-delegations.md` as current rules; resolve the conflict with `plan/adhoc/README.md` | R-10 | S, owner's machine |
| C11 | Write the short `ARCHITECTURE.md`: invariants, absences, the core concepts, in one or two screens | AW-35 | M |
| C12 | Add the three missing maps: the web-app build table, the device-to-component index in `hal/README.md`, READMEs for the areas (first `libraries/media`); a "names that differ" table; `cmake/README.md` and a test-driver reference | AW-3, AW-5, AW-6, AW-7 | M |
| C13 | `tools/check.py outline <component> [header]`: a header's declarations with their comments, bodies elided; named in `CLAUDE.md` and `vtr-worker.md` as the way to learn a library you are not changing. State the header-split rule in the skill (declarations and contracts in the public header, non-template bodies in `src/`, template bodies in `detail/`) | chapter 13; AW-42 | M |

C1 and C2 change how every session works, so they are the owner's to approve, and they
should be measured (E2) rather than assumed.

## D. Structural code work

Ordered by the hazard each removes. Every item is a refactor with the gates run, done
as pure moves where possible, and each belongs in `plan/upkeep.md`.

| # | Action | Findings | Size |
|---|---|---|---|
| D1 | Place "mirrored in `<path>`: change both" comments at every forked block in the AW-17 table | AW-14, AW-17 | S |
| D2 | Write the thirteen unwritten contracts where they are used | AW-10 | M |
| D3 | Extract `sector_cache` and the shared value types from `fat` and `exfat`; split both headers into declarations and `detail/` | AW-17, AW-19 | L |
| D4 | Revise `usb/host.hpp` for two controllers; add the abandonment case to the stream, datagram and packet contract suites | AW-18 | M |
| D5 | Shared test helpers: `run_until`, seeded RNG, `host_dma`, frame allocator, timer fakes, report printer; move cross-used fakes to `include/vtr/<name>/testing/` | AW-24, AW-26 | M |
| D6 | One address-family-parameterized listener and cookie path in netstack; family-neutral transport codecs | AW-17, AW-18 | L |
| D7 | Split `class stack` (open upkeep item), `mdns/responder.hpp`, `xhci.hpp` into declarations plus `detail/` or `src/`, then the rest of the B14 list largest first, each with its contracts written in the same change | AW-19, AW-42 | L |
| D8 | A `native_composition` class for every board, generalizing `rpi_app.hpp`; declare the variant macros; no macro changes a constant in a shared header | AW-17, AW-22 | L |
| D9 | A USB bulk packet-device core shared by `ecm_device` and `lan95xx` | AW-17 | M |
| D10 | Resolve each "two components, one job" row: merge, or one sentence in both headers | AW-21 | S to M each |
| D11 | Class and member comments for the audio libraries and the lowest-coverage components (`e1000`, `simulation`, `pools`, `dwc2`, `wide`, `uring`, `coro`) | AW-16; chapter 2, 2.2 | M |
| D12 | Convention pass: `statistics()` to `stats()`, audio test file names, `argparse` in the test drivers, fixture names | AW-25 | M |
| D13 | Remove the dead items and the pre-release compatibility shims | AW-29 | S |
| D14 | Limits refuse instead of truncating (mdns hostname, `max_fields`, the TLS extension bitmap, `dhcp::build`) | AW-31 | M |
| D15 | Mark internals (`// For X only.`); move `tls::detail::core`'s public surface out of `detail` | AW-23 | S |

D1 and D2 are comments only and should not wait for the rest. D3 to D9 change
published headers of preview libraries, so each needs its CHANGELOG entry and the
owner's agreement on timing against the M5 path.

## E. Keep measuring

| # | Action | Reference | Size |
|---|---|---|---|
| E1 | Promote three scratch scans to `tools/`: public-API comment coverage, cross-component clones, document growth | chapter 2, 2.7 | M |
| E2 | Record four session numbers at each milestone, for leads and sub-agents: calls before the first edit, searches per session, text read per session, tool error rate. Take them before and after C2 | chapter 8, 8.6 | S each time |
| E3 | Run the `upkeep` pass after each batch of merges and record its findings count as a trend | chapter 10 | recurring |
| E4 | Housekeeping outside the repository: 82 merged branches, 24 worktrees, 21 GB under `.claude/worktrees` | Q13 | S, needs the owner's go-ahead (deletion) |
| E5 | Repeat this review's scorecard at M5 | [README](README.md#scorecard) | S |

## If only five things are done

1. **A1 and A4**: the falsehoods and the forty decisions. An hour, and an agent can
   trust the plan again.
2. **B3, B4 and B1**: three ratchets that stop the three fastest-growing kinds of
   drift.
3. **C2 with E2**: the instruction restructure, measured.
4. **D1 and D2**: the mirrored-code pointers and the unwritten contracts. Comments
   only; they remove the hazards that produce wrong changes.
5. **C7's `upkeep` skill and E3**: a standing clean-up pass, so that this list does not
   need writing again.
