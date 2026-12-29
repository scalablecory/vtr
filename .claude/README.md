# The instruction system

Lookup-only: query it (grep a rule), don't read it through.

Where the rules for agents live, and how each is enforced. Claude Code loads `CLAUDE.md`
in every session, a file in `rules/` when a file matching its `paths:` is read, a skill
when it is invoked, and `agents/vtr-worker.md` as a worker's system prompt. This file is
not loaded; it is the inventory.

**Writing a rule:** state the instruction alone, with its reason only where the rule would
be misapplied without it (a short clause), never its history (dates, incidents, who found
it); the owner's directions keep "the owner, DATE". Put it in the one file that loads
when it is needed, beside the rules on its subject, and merge it with one it extends.

| File | Loads | Holds |
|---|---|---|
| `CLAUDE.md` | always | the map, the invariants, the build commands and tiers, the working rules |
| `rules/code.md` | `*.hpp`, `*.cpp`, `*.h`, `*.c` | correctness rules reviews keep catching; comments, names, outputs, constants |
| `rules/errors.md` | `*.hpp`, `*.cpp` | decision 0096's how: classify, `raise`, signatures, `Throws:`, `noexcept`, handlers in coroutines, conversion boundaries, where an image's exceptions lie |
| `rules/headers.md` | `**/include/**` | what goes in a public header, `detail/`, what is public |
| `rules/tests.md` | `tests/`, `fuzz/`, `benchmarks/`, `tools/testing/` | the harness, cases, mutation, shared helpers, fuzz and bench |
| `rules/drivers.md` | `hal/**` | registers, waits and DMA, register models |
| `rules/protocols.md` | `libraries/net/`, `libraries/security/`, `research/protocols/` | sans-I/O shape, matrices |
| `rules/compositions.md` | `examples/`, `platforms/` | twins, where builds are defined, variant macros, footprint gates |
| `rules/cmake.md` | `CMakeLists.txt`, `cmake/`, `CMakePresets.json` | helpers, registry, labels, presets |
| `rules/readme.md` | `README.md`, `CHANGELOG.md` | README sections and content |
| `rules/plan.md` | `PLAN.md`, `plan/` | where plan records live, what to update when work lands, ad-hoc branches |
| `rules/toolchain.md` | toolchains, image builder, QEMU runners, `platforms/`, CPU backends | cross compilers, UEFI build, QEMU boot |
| `rules/tools.md` | `tools/**/*.py`, `tools/**/*.sh` | lint and rewrap, tests on fixture trees, imports by path, in-memory tree sweeps, tool mutation specs |
| `skills/*/SKILL.md` | on invocation | procedures: `new-library`, `add-board`, `adversarial-review`, `anti-monkeys-paw`, `debug-network`, `measure`, `profile-vtune`, `profile-uprof`, `merge-worker`, `session-review`, `upkeep`, `usage-guide` |
| `skills/new-library/*.md` | read from its `SKILL.md` when the work is of that kind | `conventions.md`, `readme-template.md`, `usage-template.md`, `checklist-wire.md`, `checklist-numerical.md`, `checklist-audio.md` |
| `skills/profile-uprof/*.md` | read from its `SKILL.md` when needed | `counters.md` (what each counter counts), `setup.md` (installing the runner and the events, with the owner) |
| `agents/vtr-worker.md` | a worker's prompt | reading, designing a change, the shared machine, quality, plan records, gates, the report, the self-review |
| `agents/intent-reviewer.md` | the prompt of the judge that `anti-monkeys-paw` starts | what counts as the owner's intent, the two steps, what a finding needs, the verdict |
| `skills/anti-monkeys-paw/intent-file.md` | read before `INTENT.md` is written | what goes in `INTENT.md`, how a statement is refined and confirmed, how to ask the user |

`INTENT.md`, at the root, is what the owner wants the project to be; no session loads it
by itself. `plan/rules.md` is outside this directory and loads with neither: it holds the
plan's policy (scope and who decides it, what a claim needs, the quality bar, library
obligations, the owner's standing directions), and `CLAUDE.md` and the worker file send
agents to it. This directory holds how the work is done; a policy repeated here is a
pointer to its home there. When documents disagree, the order in `CLAUDE.md` ("When
documents disagree") decides.

## States

- **Enforced:** a hook, check, compiler flag or harness fails on a violation, with no
  exception list. The rule's prose is one line naming the check.
- **Ratcheted:** today's violations are listed; the list may only shrink; a new violation
  fails.
- **Advice:** judgment applied when relevant. Nothing fails on it; review is the guard.
  Advice that a tool reports without failing (a warning) says so.

Where each check runs: hooks on every Bash call (`.claude/settings.json`);
`tools/check.py lint` per changed file; `tools/check.py gate NAME[,NAME...]` per component
(lint, deps, which stops it on failure, then tests on three presets, the link probe,
standalone, release; lint, deps and the probe once for several); `tools/ci.sh deps`,
`compliance`, `release`, `standalone`, `format` and `tidy` over the tree (the outer tier
runs format, deps, compliance, the changed components' linux-gcc tests and the tidy of
what changed; the last line all of them, and linux-gcc's whole tree).

## The inventory

Every rule of `CLAUDE.md`, `plan/rules.md`, the skills and `agents/vtr-worker.md`, with
its state and home. "Home" is where its text lives; a rule stated in two places names the
second as a pointer.

### Invariants (`CLAUDE.md`)

| Rule | State | Check |
|---|---|---|
| Dependency direction (`libraries/` not on `platforms/`; `http`, `uring`, `executor` rules) | enforced | `ci.sh deps` (`check_deps.py`, `rules.json`) |
| OS, hardware and firmware headers and inline assembly only in `hal/` and `platforms/` | enforced | `ci.sh deps` |
| Three implementations per I/O abstraction, one contract suite | advice | |
| Strict pay-for-use | enforced where a footprint gate exists, else advice | `footprint.py` gates; `check_release.py` (the named gate exists) |
| Ownership and lifetime (buffers, cancellation, generations, nothing held across `co_await`, named coroutines) | advice | |
| Errors: exceptions and RTTI per decision 0096 (on in every build; failures throw `vtr/core/failure.hpp`'s kinds; home `rules/errors.md`) | advice, with E9's lints | `freestanding_link_probe` (throws and catches through the in-tree runtime); `unwind_frames_qemu` |
| Freestanding: no hosted allocator, OS threads or hosted static init; the page heap and pools, or the general heap where decision 0205 item 6 puts it | enforced for portable and driver kinds | `vtr_freestanding_probe`, `freestanding_link_probe` (`check.py gate` builds both) |
| Single core first | enforced for what the profile builds | `kvm-x86_64-1core` preset (`VTR_MAX_CORES=1`) |
| No hardware dependency outside the cloud-host and physical-hardware phases | advice | |
| From scratch; third-party dev tools need a decision record | advice | |
| Untrusted input is fuzzed | enforced when the README declares the input | `check_release.py` (`Untrusted input:` line) |
| Secrets and seeds from entropy; config fields without default | enforced per field by the compiler; advice for new fields | |
| Every composition has a simulated twin | advice | |
| Performance claims need numbers (benchmark exists) | enforced | `check_release.py` |
| Performance claims need numbers (first numbers and machine in the README) | advice | |
| Floating point evaluated as written (`-ffp-contract=off`) | enforced | `vtr_profile`; `linux-fma` numeric tests in the last line |
| Failures are not timeouts; device waits bounded | advice | |
| Timer armed and disarmed on its executor's core; arming cannot fail (decision 0093) | enforced for the executor's timers; advice for the core rule | `exec::executor::arm` is `void ... noexcept` |

### Working rules (`CLAUDE.md`)

| Rule | State | Check or note |
|---|---|---|
| Never llvm-mos `clang*`; pinned compilers | enforced in presets | `CMakePresets.json` absolute paths |
| Read an API's header before calling it | advice | |
| Files through Edit and Write, never shell edits | enforced | `tools/hooks/no_shell_edits.py` |
| Read before Edit in a worktree | enforced | the harness |
| Re-read after a tool rewrites files | enforced | the harness refuses an Edit of a changed file |
| Build through `check.py`; don't filter its output | advice | |
| `check.py list` before guessing names | advice | phase 13h's B17 puts it in the tools' error messages |
| Keep output out of the context; long jobs in the background | advice; the harness blocks foreground sleep | `tools/wait.py` caps each call at 100 s and prints the command that resumes the wait |
| Dependent commands in sequence; no commit with conflict markers | enforced for markers, advice otherwise | `tools/hooks/no_conflict_markers.py` |
| No `git add` or commit beside a mutation run | enforced | `tools/hooks/no_commit_beside_mutant.py`, `tools/commit_checks.py` |
| At most two build-heavy agents; quiet machine for measurements | advice | |
| Three tiers under 5, 20 and 60 minutes | enforced | `tools/ci/run.py` stops a tier at its budget |
| A test over a minute is a defect (measured on linux-gcc at load up to 16, `tests.md`) | advice; a hard limit at 120 s | `vtr_test`'s default ctest timeout |
| No last-line run until M5 | advice | the owner, 2026-12-13 |
| A finished feature's tests take ten minutes, three of them mutations | enforced when run | `check.py done` stops itself; `merge.py push` asks for it |
| Implemented means complete and robust | advice | `adversarial-review`; `compliance.py check` for matrix claims |
| Production-grade quality bar | advice | home `plan/rules.md` |
| Scope belongs to the owner, unless a delegation covers it | advice | home `plan/rules.md` item 6 and "The owner's standing directions" |
| Standing directions to memory, and to `plan/rules.md` when they bind every session | advice | |
| Instructions can be wrong: fix them in the same commit | advice | |
| Commit per unit of work; no build output; pushing needs a go-ahead | advice | |
| The development process: the lead's loop (two build-heavy workers, light ones beside; merge, self-review, file its lessons in the same turn); remove a worktree only after its self-review is merged | advice | home `skills/merge-worker` (section 0) |
| Which document wins | advice | |

### Plan, toolchain and test rules (homes outside `CLAUDE.md`)

| Rule | State | Home |
|---|---|---|
| Plan records: tick, status row, "Last updated", history line, `done/` | advice | `rules/plan.md` |
| `PLAN.md`'s "What's left" regenerated with each tick; no phase file in `plan/` without an open item; a size for each plan file, 25 lines for an open item, one shape for a phase file (`tools/plan/over.json` only shrinks) | enforced (`tools/plan.py check`, in `ci.sh deps`) | `rules/plan.md` |
| A backlog count in a plan cites `tools/lint/backlog.py CHECK`, not a number | advice | `rules/plan.md` |
| Ad-hoc branches | advice (`tools/adhoc.py list` reports disagreement) | `rules/plan.md` |
| Self-reviews | advice | `rules/plan.md`, `agents/vtr-worker.md` |
| GCC TSan under `setarch -R` | advice | `rules/toolchain.md` |
| UEFI build notes; QEMU boot; other targets | advice (the presets encode them) | `rules/toolchain.md` |
| Harness: no case fails; skip is not a pass | enforced | the harness; `rules/tests.md` |
| `SKIP("why")`, never an early return | advice | `rules/tests.md` |
| Prove a test with `tools/mutate.py` | advice | `rules/tests.md` |
| ASan runs long tests small | advice | `rules/tests.md` |
| Netns tests re-exec under `unshare -Urn` | enforced by the helper | `rules/tests.md` |
| Tier details (ledgers, carry-over) | | `tools/README.md` |
| `wait.py`, `soak/summary.py`, `ab.py`, `bump.py` and the other tools | | `tools/README.md` |
| Presets and what each builds | | `cmake/README.md` |

### `plan/rules.md`

| Rule | State | Check |
|---|---|---|
| Standing quality bar | advice | |
| Builds, tests and benchmarks outside the full tree | enforced | `ci.sh standalone`; `check_release.py` |
| Documented API, ownership contract, standalone example | enforced for the section and example | `check_release.py` |
| Dependency rules | enforced | `ci.sh deps` |
| Pay-for-use contract and tests | enforced where a gate is named | `check_release.py` (`Footprint gate:`) |
| ASan and UBSan, TSan where threaded | enforced when run | `check.py gate` (ASan); the last line (TSan, ASan) |
| Parsers fuzzed | enforced when declared | `check_release.py` |
| Freestanding-capable libraries build freestanding | enforced | `vtr_freestanding_probe` (templates), `freestanding_link_probe` (compiled code) |
| Three implementations per abstraction | advice | |
| A second implementation revises the concept's header and contract suite | advice | |
| No compatibility layer before 1.0 without a named outside consumer | advice | phase 13h's B12 and D13 report and remove today's |
| Decisions recorded; status only in the record and index | advice; `Governs:` lines enforced | `tools/decisions.py check` (`ci.sh deps`) |
| File and function size | ratcheted | `check.py lint` (`size`: `tools/size/size_check.py`, `exceptions.json`); `ci.sh deps` over the tree |
| What "implemented" means, items 1 to 5, 7 to 9 (8: code and documents describe what is; 9: the work deletes what it made obsolete) | advice | `adversarial-review` |
| Item 4: a claim names a test that exists | enforced for matrices | `compliance.py check` |
| Item 6: deferral is the owner's; protocol deviations (none on output; on input a named compatibility exception; a later RFC's update or a BCP is a reason) | advice | home `plan/rules.md`; `rules/protocols.md` points to it |
| Status vocabulary: `compliance.py`'s `VOCABULARY` | enforced for matrices; advice for READMEs and plan files | `compliance.py check` |
| A tick names its evidence; a gap is an unticked sub-item | advice (phase 13h's B7 enforces "no `partial:` under a tick") | `rules/plan.md` points to it; how ticks, moves and `plan/done/` are recorded is `rules/plan.md`'s |
| Closing a phase: when its goal is met; leftovers move word for word; the owner approves each list; "the next phase" is by `PLAN.md`'s order | advice | `tools/plan.py check` (a phase file with no open item) |
| Exhaustion policy by layer; absorbed exhaustion counted; retry suspends | advice | |
| Timers: arming cannot fail; armed and disarmed only on the owning executor's core | enforced for `arm()`'s signature and part of the ownership (decision 0093); advice otherwise | `exec::executor::arm` is `void ... noexcept`; `timer_heap` panics on a foreign root |
| The owner's standing directions (delegation under the M5 goal, ad-hoc decisions, start the next phase, phase 13i's terms, exceptions as an open direction) | advice | home `plan/rules.md`; memory keeps the owner's copy |
| External test evidence 1 to 4 | advice | |
| Release labels | enforced for the `Status:` line's form | `check_release.py` |
| `## Files` sections | ratcheted | `check_release.py` (`FILES_PENDING` may only shrink) |
| Usage stays the best showcase: a branch changing a public header of a component with a `USAGE.md` changes the guide or its examples, or its CHANGELOG says `Usage guide unchanged: <why>` | enforced for the change; advice for the guide's quality | `check_release.py` (`tools/usage/usage_current.py`) |

### Skills

| Skill | State | Note |
|---|---|---|
| `new-library` steps 0 to 5 | advice (a procedure); step 4's gate enforced when run | code and test rules moved to `rules/code.md`, `rules/tests.md`; README shape to `rules/readme.md`; matrices to `rules/protocols.md` |
| `new-library` exemplars, one per kind | advice | not yet conforming themselves (phase 13h's C4 sub-item) |
| `new-library` "second of a family: extract first" | advice | review; the lead's merge |
| `new-library` "`check.py list NAME` before naming" | advice | |
| `new-library` domain checklists (wire, numerical, audio) | advice | reference files `checklist-*.md` |
| `new-library` conventions table | advice for new code; two rows ratcheted | `check_release.py` (`test-files`, `config-valid`; backlog in `ratchet.json`) |
| `new-library` README template | ratcheted | `check_release.py` (its fields; `Names:` line, matrix line and `HEADINGS` in `readme_checks.py`) |
| `adversarial-review` | advice (a procedure) | |
| `adversarial-review` close-out questions (five) | advice | the report must answer each |
| `debug-network` | advice (a procedure and known traps) | |
| Freestanding-runtime link error: add the function to `platforms/uefi-common/src/runtime.cpp` | advice | `rules/toolchain.md`; `new-library` step 4 |
| `merge-worker`: the loop (slots, refilling, telling running workers), the brief (busy list, per-worker anchor lines, reserved decision numbers), merge, resume for the self-review, file its lessons, then remove the worktree | advice | |
| `merge-worker`: checks after a merge | enforced when run | `check.py done`, `merge.py push`; `ci.sh compliance` when a matrix changed |
| `upkeep`: the scans, pure-move fixes, a trend row per pass in `plan/upkeep.md` | advice (a procedure); each scan enforced when run | `size_check.py`, `ci.sh deps`, `decisions.py`, `compliance.py`, `adhoc.py`, `ci.sh status outer`; the scans of phase 13h's wave 3 and E1 join when they land |
| `add-board` | advice (a procedure); its tests enforced | the footprint gate, QEMU and netns tests, the twin in ctest |
| `session-review` | advice (a procedure) | `tools/sessions/stats.py`, `digest.py` |
| `usage-guide`: a guide in the template's shape, every code block an example's text, every example's output compared, the index current | advice (a procedure and the grade); the shape, blocks and index enforced | `check_release.py` (`tools/usage/usage_guide.py`); `tools/usage/usage.py check` (`ci.sh deps`); `vtr_example`'s `OUTPUT` tests |
| `measure`: through the lock, load recorded | enforced for the tools that take the lock | `tools/perf/lock.py` (refuses a busy machine, exit 75); `bench/collect.py`, `perf/ab.py`, `perf/vtune.py`, `perf/uprof.py` |
| `profile-vtune`: hardware hotspots, fixed work and compact saved reports | enforced by the wrapper; attribution and comparison advice in the skill | `tools/perf/vtune.py`, `tools/tests/test_vtune.py`; `.agents/skills/profile-vtune` links to the same skill for Codex discovery |
| `profile-uprof`: timer profiles of Windows builds, counters of the whole program, nothing elevated but the installed runner | enforced by the wrapper; reading the result is advice in the skill | `tools/perf/uprof.py`, `tools/perf/win_counters.py`, `tools/tests/test_uprof.py`, `tools/tests/test_win_counters.py`; `.agents/skills/profile-uprof` links to it |

### `rules/code.md`

| Rule | State | Check or note |
|---|---|---|
| Correctness rules reviews keep catching | advice | |
| Every public header opens with a comment; every public type with a body, and every concept, has a line | ratcheted | `check.py lint`: `header-comment`, `type-comment` (`tools/lint/source_lint.py`, `tools/lint/ratchet.json`) |
| Contracts on public functions; member comments; comments say what the code cannot | advice; coverage reported | `source_lint.py --coverage` (per component, not a check) |
| No review id, phase or project date in a comment or test name | ratcheted | `check.py lint`: `history` |
| No history or promises in a comment; prose names a constant | advice | |
| Comment still on its subject after an insertion | ratcheted for a function's comment left above a type, alias or concept | `check.py lint`: `stranded-comment` |
| Mirrored blocks and must-match tables name each other | advice | |
| Names as long as their reach: one-letter public parameters and data members, one-letter locals past 30 lines, `l` | ratcheted | `check.py lint`: `short-name` |
| Names: the rest (one meaning per letter in a function, `co_await` reach) | advice | |
| Out-parameters named `out` (non-const reference or pointer to a scalar, public functions) | ratcheted | `check.py lint`: `out-name` |
| Outputs by value; unwritten parameters `const` | advice | phase 13h's B15 sub-item: tidy's `readability-non-const-parameter` |
| Named constants with unit and source; units in config names; designated initializers; limits refuse | advice | |
| File and function size: the ratchet's mechanics | ratcheted | the limits are `plan/rules.md`'s; `check.py lint`: `size` (`tools/size/exceptions.json`) |
| A public header over 400 non-blank lines, half in bodies, is split (`rules/headers.md`) | ratcheted | `check.py lint`: `header-bodies`; the split itself: `tools/lint/split_header.py` (no `inline` on templates, declarations and comments stay, entries moved by `move_entries.py`) |
| A split is a pure move: the images that include the header match main's per symbol (`rules/headers.md`) | enforced when run | `footprint.py diff --symbols --same` (`IMAGE -p PRESET` builds the merge base's side in its own worktree) |
| No `<memory>`, `<chrono>`, `<thread>` or stream header in a header under `include/` (`rules/headers.md`) | ratcheted | `check.py lint`: `heavy-include` |
| Python is found once, in `cmake/vtr.cmake` (`rules/cmake.md`) | checked | `check.py lint`: `find-python` |
| No `.value()` on `std::optional` or `std::expected` in library code (`rules/code.md`; decision 0096 item 11) | ratcheted | `check.py lint`: `value-call` |
| No `&&`, `\|\|`, `?:` or comma operand after a `co_await`, and no `co_await` beside `&&` or `\|\|` in a loop condition (`rules/code.md`; GCC 13 and 14 miscompile both) | ratcheted | `check.py lint`: `await-operand` |
| A test of a panic asks for its message: `panics_with(`, not `panics(` (`rules/tests.md`) | ratcheted | `check.py lint`: `any-panic` |
| No function of the exception runtime both `[[noreturn]]` and `noexcept` (`rules/toolchain.md`, Cortex-M) | checked | `check.py lint`: `noreturn-nothrow`; `cortex_m_propagating_saves` on qemu-cortex-m |
| No `fixed_buffer_pool` in a composition under `platforms/` or `examples/` outside simulations and tests (`rules/compositions.md`; decision 0113 item 7) | checked | `check.py lint`: `fixed-pool` |

### `rules/errors.md`

| Rule | State | Check or note |
|---|---|---|
| Classify by decision 0096 item 4; failures through `vtr::raise`; a library's domain, `domain_of` and `to_errc` beside its enum | advice | `failure_kind` holds a kind's shape at compile time |
| One signature per operation; `Throws:` lines; README `### Errors` | advice | E9's gates |
| `noexcept` required, expected and forbidden | advice | E9's gates: `bugprone-exception-escape`; 13j's D23 for the callback concepts |
| No `co_await` in a handler; a retry suspends after a failure | enforced for `co_await` (the compiler); advice for the retry | |
| `catch (...)` only at the named conversion boundaries | advice | E9's lint (R13) |
| No `exception_ptr` held across a suspension in library code (the four-slot pool) | advice | the pool panics when exhausted |

### `agents/vtr-worker.md`

| Rule | State | Check |
|---|---|---|
| The brief and later messages kept in `build/brief.md`, read again after each summary | advice | |
| A worker's own runs: 5 minutes while developing, `check.py done` at the end, changed mutation entries only, a named fuzz target for 60 s, 5 repeats, no `ci.sh standalone` | advice; `done` and a mutation run stop at 10 minutes | `done.py`, `mutate.py` |
| `main` as a ref is `origin/main`; no two builds of one preset at once | advice | |
| No installs, reports to other projects, names, addresses or keys in the tree; the Windows PC's own rules | advice | |
| Read `plan/rules.md` and the plan item; bounded reading (the component, one exemplar, others' READMEs and header comments, decisions and matrices by section) | advice | |
| `.claude/` agents, skills and rules are documents; settings and hooks are configuration | advice | |
| Callers converted before an interface changes; old output grepped in the compositions' tests; `footprint.py diff --symbols` at the first build of a change an image links | advice | |
| Build and test only what you touch; no outer or last-line | advice | |
| Build linux-clang too | enforced in `check.py gate` | |
| One writer per tree (`gate`, `lint --fix`, `mutate.py`); scratch in a per-task subdirectory | advice; one `mutate.py` per tree enforced | `mutate.py`'s lock |
| Background jobs: one per command, no watch loops | advice; the harness blocks foreground sleep | |
| Stop only your own processes | advice | |
| No git outside your worktree; the brief names the busy files | enforced for git | a harness hook |
| A named test that fails without the behaviour; mutations in `tests/mutations.json` (`mutate.py --spec`); for tools, `--cmd` | advice | `mutate.py` runs the spec; home `rules/tests.md` |
| A surviving mutant on a defensive line no model reaches is recorded in Verification | advice | `"expect": "survives"` in the spec, which `mutate.py --spec` holds to |
| A mutation spec still applies after the code moves | enforced | `mutate.py --check-spec` in `ci.sh deps`, and in `check.py lint` on the specs a change touches |
| No `-fno-exceptions` or `-fno-rtti` outside `cmake/` without a reason (decision 0096) | enforced | `exception_flags.py` in `ci.sh deps` |
| Removing an API: grep for the old name (again after merging main); what it made obsolete goes (home `plan/rules.md` item 9) | advice | |
| Gaps and open findings as unticked sub-items, under the brief's anchor line | advice (phase 13h's B7 enforces "no `partial:` under a tick") | home `rules/plan.md` |
| Don't edit `PLAN.md`, `history.md`, `milestones.md` unless the item names them | advice | |
| Update READMEs, CHANGELOGs and indexes | enforced for fields | `check_release.py` |
| Decision records are `proposed`; the number the brief reserves, else `ls` at commit | advice | |
| A comment-only change: format and a header compile (a `//` edit in a `.cpp`: format only); a documents-only item builds nothing, greps the text it replaces and every path it cites, and reports those in place of tests and mutations | advice | |
| Before the first gate: `ci.sh deps`, then `gate --only release,lint`; rerun only failed steps | advice | |
| Merge main; rerun what it touches; `ci.sh deps` (reconfigure on false errors; it runs `decisions.py check`); `ci.sh compliance` when a matrix or a cited file changed | enforced when run | |
| The report: items, tests, mutations, gates, code copied, index files edited, decisions added, upkeep items done, the brief's steps run or not; the self-review after the merge | advice | |
