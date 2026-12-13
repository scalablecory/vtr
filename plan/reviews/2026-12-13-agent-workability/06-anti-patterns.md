# 6. Anti-patterns that need correcting

Chapters 3 to 5 cover organization, comments and separation. This chapter collects the
recurring habits that fit none of those, ranked by what they cost a future session.
Each is a pattern, seen in several areas by reviewers who did not compare notes.

Absent, and worth saying: no `TODO` markers, no commented-out code found, no `util` or
`helper` grab-bag components, no exceptions or RTTI leaking into portable code, no
`CHECK(true)` tests reported. The anti-patterns here are subtler than the usual list.

## AW-25. Every session invents its own conventions (high)

The same job is done several ways because each worker chose locally. The area notes
hold seven tables of these; the ones an agent meets most:

| Job | Variants in the tree | Suggested standard |
|---|---|---|
| Statistics | owned, read by `stats()`; owned, read by `statistics()` (quic); owned by the caller and passed in (http, http2, ntp); nested `stats_t`; loose accessors | owned, `X_stats`, `stats() const`; every counter says what increments it |
| Config | copied (6 protocol libraries); pointer kept, lifetime unstated (8 constructors) | copied; a borrow says "must outlive" at the constructor |
| Config validation | `static valid(config)`; free `valid(config)`; `sanitized()` silent clamp; none | a `valid()` beside every config struct |
| Errors | `enum class error` plus `result<T>` alias; bare `std::expected<T, error>`; `std::optional`; `bool` plus out-parameter; `bool failed` in a result struct; an alert enum; status enum inside the value | `error` enum plus `result<T>` per library (`CLAUDE.md` says only "errors use `std::expected`") |
| Exhaustion | empty lease; `nullptr`; `false`; `io::error::no_buffer_space`; `expected`; panic | by layer, written down once |
| "Timer could not be armed" | suppress sends and yield (dhcp); return from `run()` (dhcp6); an error code (ntp); count and continue (mdns, http) | one policy in `plan/rules.md` |
| Register access in drivers | typed `reg` and `field`; typed `reg` then `.raw()` with hand masks; offset constants with private `rd`/`wr`; a private concept | typed fields; mixed-access registers must list fields |
| Device model naming | `sim_<dev>.hpp`, `<part>_model.hpp`, `models.hpp`, `model_bus.hpp`; options as `sim_options`, `model_options`, `options` | `<dev>_model` with `<dev>_model::options` |
| Test fixture type | `setup`, `lab`, `net3`, `fixture`, `env`, `rig`, `world`, `harness` | `fixture` |
| Test and file names | `<lib>_test.cpp`; `tests/test.cpp` in ten libraries; targets with and without the library prefix | derived from the directory name |
| README sections | 69 distinct second-level headings over the 98 READMEs under `libraries/` and `hal/`; ownership under six titles | one fixed set, checked |
| Fuzz corpus directory | `fuzz/corpus`; `fuzz/<target>_corpus` | the second |
| Python test drivers | `argparse`; hand-parsed `sys.argv` (a mistyped flag is silently ignored) | `argparse`; unknown flags fail |
| Type-name case | snake_case everywhere; `wide::UInt<Bits>` | record why, or rename |

(Notes [1](areas/01-core-io.md), [3](areas/03-net-app.md), [4](areas/04-security-storage.md),
[5](areas/05-time-media.md), [6](areas/06-platform-hal.md), [7](areas/07-composition-build.md):
"Inconsistencies between components".)

An agent generalizes from whatever it reads nearby, so each variant seeds more of
itself. The cost is not style. It is that knowledge of one component stops
transferring to the next, which is the whole value of the uniform directory layout.

[Chapter 13](13-follow-up-questions.md), section 13.1, counts how many components
follow each of sixteen patterns: the ones a tool carries are at 98 of 98, and these
idioms are at a fifth to a half.

*Recommendation.* A one-page conventions table as a reference file of the
`new-library` skill (the table above, standard column only), and one canonical example
per component kind that actually follows it ([chapter 9](09-rules-and-skills.md), R-6;
C4). The two rows that are policy and not style, exhaustion by layer and "timer could
not be armed", go to `plan/rules.md` beside "failures are not timeouts" (C8). Convert
the cheap ones in one pass (D12): `statistics()`, the `test.cpp` file names, the
hand-parsed flags, the colliding names of AW-5. Check the three that a text scan can
check (B18). Do not convert the rest for its own sake; convert a component when it is
next opened.

## AW-26. Test scaffolding is re-typed in every test file (high)

| Helper | Copies |
|---|---|
| `struct hook_t : detached_hook` and its run-until-done loop | 75 definitions in 47 files |
| splitmix64 seeding (`0x9e3779b97f4a7c15`) | 23 files, though `random::seeded_source` and `sim::rng` exist |
| `struct host_dma` DMA fake | 6 drivers, with `capacity` meaning two different things |
| "contract case failed" report printer | 44 occurrences in 32 files |
| Counting frame allocator `test_frames` | 4 protocol test files, drifting |
| Fake timer services (still, full) | 4 |
| Hex decode | 5 in `security` alone |
| `fixed_clock` | 3 inside `tls` |
| Block-device `wait` loop | 6 |
| `keyboard_model`, `raw_peer` | 2 and 3 |
| Echo HTTP handler | 4 |

(Counts for the first three were re-run for this report; the rest are from the area
notes' "Duplicated helpers" tables.)

`tools/testing` is the harness and has no helpers beyond the macros. `vtr/io/testing/`
and `vtr/exec/testing/` exist and hold a few shared fakes, which shows the place is
known. A worker writing a test in its own worktree types the helper again because
finding the existing one costs more turns than writing it.

*Recommendation.* Put the most-copied helpers where a search finds them (D5):
`run_until` in `vtr/exec/testing/`; `host_dma` in `machine/testing/`; the frame
allocator and the two timer fakes in `vtr/io/testing/`; the contract-report printer in
`tools/testing`. For random numbers nothing new is needed: replace the splitmix copies
with `random::seeded_source`. List the helpers and their paths in the scoped rule file
for tests (`tests.md`, C2), with "search this list before writing a fake, a byte
pattern, a run loop or an RNG". Report, in the upkeep pass, any `struct` name defined
in three or more components' `tests/`, `fuzz/` or `benchmarks/` (B12).

## AW-27. Process narration leaks into the product (medium)

The plan and review system is thorough, and its vocabulary has leaked into places
where it is noise or goes stale:

- review ids, phases and dates in code comments (AW-13) and in 23 test names;
- 17 review-id references in one CMake file;
- READMEs that narrate decisions ("decided by Claude under the delegation,
  2026-12-11, review P9A-7") and past behaviour ("before 2026-12-08 each pass
  broadcast a DISCOVER");
- README "Verification" sections that are lab notebooks: 22% of all README bytes;
  `gpsdo`'s is 140 lines of semicolon-joined measurements; `usb`'s holds a 30-line
  ledger keyed by review id ([notes 8](areas/08-docs-plan.md), finding 12);
- a sentence in a README about a review "tracked for the current change".

The rule that feeds the last two is itself split: the skill allows "the commit message
or the README's Verification" for mutations, and `vtr-worker.md` says "record the
mutations in the component's README". Workers follow the worker file.

*Recommendation.* One sentence of policy, in `plan/rules.md` (C8): **the code and the
README describe what is; the commit, the CHANGELOG and the plan describe how it got
there.** Its consequences, each with one home:

- Ids and dates out of comments and test names: the lint of AW-13 (B4).
- Mutation specs go to `tests/mutations.json` beside the tests (as
  `tools/audio-artifacts/mutations.json` already does), where they can be rerun. The
  skill and `vtr-worker.md` both say so (C4, C5).
- Measured results and per-test evidence go to the component's `tests/README.md`. The
  README's Verification section keeps a summary of at most fifteen lines (the README
  template, C4; the existing sections are moved in D20).

## AW-28. Soft rules are outrun (high as a process pattern)

The size rule of 2026-12-11 warns and never fails. Two days later twelve new files and
functions are over it and two files on its exception list have grown. `## Files` is
required by a check that exempts 33 components. The README opening rule exists in the
skill and three of the skill's own exemplars break it. `plan/upkeep.md`'s rule that
each split is ticked was not followed when workers did the splits. In the transcripts,
the prose rules about `sed -n`, `sleep` and `check.py list` did not change behaviour and
the one rule with a hook did ([chapter 8](08-sessions.md), section 8.3).

This is the pattern to correct first, because every other recommendation in this review
is a rule, and a rule added the way these were added will meet the same end.

*Recommendation.* For each rule choose one of three states and say which (R-1, C1):
**enforced** (a hook, lint or check fails, with no exceptions), **ratcheted** (existing
violations are listed and may only shrink; a new one fails), or **advice** (it is in a
skill or a scoped rule file, read when relevant, and nobody claims it holds). Move the
size rule and the `## Files` rule to ratcheted first (B3, B2): a file not on the
exception list that crosses the limit fails `lint`, which `gate` runs, and an entry on
the list may not grow.

## AW-29. Pre-release compatibility and dead code (medium)

- `audio-process` keeps compatibility shims and a `static_assert` on the layout of a
  pre-refactor shape of a 0.1.0 library that never shipped. An agent adding a field
  hits an assertion about a layout from two days earlier with no stated consumer
  ([notes 5](areas/05-time-media.md), finding 4).
- Dead items found while sampling: `executor::schedule()` (duplicates `yield()`, no
  callers), `sim::op_payload::kind`, `stream_cases::fill`, `HOSTED_ONLY` in
  `vtr_library`, `tmp117`'s `cfg::eeprom_busy`, `request_fields::broadcast = true` (a
  default every caller overrides to the opposite), `x509`'s `decode_ecdsa_signature`
  (tests only), a `(void)a;` that reveals an allocator not passed on
  (notes [1](areas/01-core-io.md) finding 8, [3](areas/03-net-app.md) finding 7,
  [6](areas/06-platform-hal.md) finding 13, [7](areas/07-composition-build.md) finding 6).

Dead code is a tax on an agent in a specific way: it reads as intent. An unused config
field or default says "this is supported".

*Recommendation.* Remove the items listed and the `audio-process` shims (D13). A rule
in `plan/rules.md` (C8): no compatibility layer before 1.0 unless the README names the
consumer. Add an unused-symbol report (public functions with no caller outside their
own tests) to the upkeep pass (B12).

## AW-30. Tests that cannot say what failed, and tests named for their origin (medium)

- `mdns_test.cpp` has 33 scenario coroutines that reduce up to seven conditions to
  `*ok = a && b && c && d`, with `TEST_CASE` bodies of `CHECK(rule_holds(x))`. A failure
  reports `false`. `dhcp`'s tests record what they saw into the fixture and check fields
  one by one ([notes 3](areas/03-net-app.md), finding 10).
- 23 test names (26 in `platform` and `hal` by a wider pattern) carry a review id:
  `"usb: review P13BU-1 a device failing enumeration..."`. Five test sections are
  banners naming a review.
- One test builds a stream pair it never uses and tests something else
  (`simulation/tests/lifetime_test.cpp:117`; [notes 1](areas/01-core-io.md)).

*Recommendation.* A rule in the scoped rule file for tests (`tests.md`, C2): a scenario
records what it saw, and a `TEST_CASE` checks observable fields with `CHECK_EQ`.
Rewrite the 33 `mdns_test.cpp` scenarios that way, since the responder is due a split
anyway (D19). No ids in test names: the lint of AW-13 covers it (B4).

## AW-31. Silent limits and truncation (medium)

Places where the code quietly does less than asked, with nothing at the config field:
mdns truncates the hostname to 50 bytes with no error; `http::limits::max_fields` above
64 is silently capped by a second constant; `monitor_config::recover` is clamped to a
128-entry window; the TLS client's extension bitmap ignores types of 64 and above;
`dhcp::build` documents a 548-byte buffer and checks nothing
(notes [3](areas/03-net-app.md) finding 8, [4](areas/04-security-storage.md) finding 6,
[5](areas/05-time-media.md) finding 7). `plan/rules.md` already says a drop has a
counter; the same reasoning applies to a clamp.

*Recommendation.* A line in the scoped code rule (`code.md`, C3): a limit is a named
constant, and a value over it is refused (an error or a `static_assert`), not
truncated; if clamping is intended, the config field's comment gives the maximum. Fix
the five cases above (D14).

## AW-32. Shared index files are where parallel work collides (medium)

The most-edited files are not code: `PLAN.md` (111 commits), the decisions index (68),
the root `CMakeLists.txt` (55), `CLAUDE.md` (48), `libraries/README.md` (43),
`standards.md` (42), `registry.json` (41). Every worker appends to them, so merges
conflict there (96 merge commits; `vtr-worker.md` already tells workers to take a
decision number at commit time because numbers collide). Rows in these files have also
grown into paragraphs: `standards.md` has a line of 1,542 characters, and a long line
that two workers extend is a conflict every time.

*Recommendation.* Generate every index that lists files (B10): the decisions index, the
component rows of the area and backend tables, the review index and the compliance
index, each from the files it lists ([notes 8](areas/08-docs-plan.md), recommendation
2). Let the root `CMakeLists.txt` add components from the registry instead of one
hand-written line each. What remains hand-edited (`standards.md`, `PLAN.md`'s table)
is one short line per entry, sorted, so that two workers' additions merge cleanly; the
rule goes in the scoped rule file for the plan (`plan.md`, C2).

## AW-33. A failing check names the problem and not the remedy (low to medium)

The tools are well made and their output is already shaped for an agent (one line per
step, a short excerpt, a log path), which the research singles out as high-value
([chapter 1](01-research.md), P7). What is missing is the next step. A failure rarely
says what to do: `check_release.py` saying a README lacks `## Files` is a finding;
saying "add `## Files`: one list item per file under `include/` and `src/`, see
`hal/ti/README.md`" is a fix. The transcripts show what agents do instead: they read
the tools' source to learn what a check wants (`tools/check.py` 57 times, `qemu_run.py`
31, and `check_release.py` and `ci.sh` dozens of times each through `sed -n`). The
missing reference for the build helpers is AW-7.

*Recommendation.* Each check's failure message carries the remedy and an example path
(R-4 in [chapter 9](09-rules-and-skills.md) drafts five; B17). This is the cheapest
high-return change in the review: the message arrives exactly when the agent needs it
and costs no always-loaded context. Every new check in group B is written this way
from the start.
