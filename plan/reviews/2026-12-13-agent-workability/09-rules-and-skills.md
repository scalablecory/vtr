# 9. Rules, skills, agents and hooks: what to change

The instruction system today: `CLAUDE.md` (337 lines, 24.7 KB, loaded in every
session), three skills (`new-library` 197 lines, `debug-network` 87,
`adversarial-review` 83), one agent definition (`vtr-worker`, 74 lines), two Bash hooks
(no shell edits, no conflict markers), `plan/rules.md` (135 lines) and ten memory files
on the owner's machine. This chapter says what to change, with draft text where a
change is small.

The three results that shape every recommendation here:

1. In this repository's own transcripts, the rule with a hook held and the prose rules
   about tool habits did not ([chapter 8](08-sessions.md), 8.3).
2. Vendor guidance and the practitioner reports agree on the shape: a short always-loaded
   file that is a map, rules scoped to the paths they govern and loaded on demand,
   procedures in skills, and anything that must always hold enforced by a tool
   ([chapter 1](01-research.md), P1 to P5). Anthropic's own target is under 200 lines
   per `CLAUDE.md`.
3. Seventeen rules are written in more than one place here and nine have diverged
   ([chapter 7](07-documents-and-plan.md), AW-36).

## R-1. Give every rule one of three states

Today every rule is prose with the same weight. Sort them:

| State | Meaning | Where it lives |
|---|---|---|
| **Enforced** | A hook, lint, check or the compiler fails | The tool. Prose is one line naming the tool. |
| **Ratcheted** | Existing violations are listed; the list may only shrink; a new one fails | The tool and its exception file |
| **Advice** | Judgment an agent applies when relevant | A skill or a path-scoped rule file, read on demand |

Proposed state of the current rules:

| Rule | Today | Proposed |
|---|---|---|
| Dependency direction; OS headers only in `hal/` | enforced (check-deps) | keep; delete the three prose copies of the lists |
| No shell edits; no conflict markers | enforced (hooks) | keep |
| A test that runs no case fails; a skip is not a pass | enforced (harness) | keep |
| File and function size | soft warning | **ratcheted**: a file not on the list that crosses the limit fails `gate`; a listed entry may not grow |
| `## Files` in READMEs | check with 33 exemptions | **ratcheted**, compared with the directory both ways; exemptions get an end date |
| Component has a row in its parent README | none | **enforced** (new, AW-1) |
| No review ids, phases or dates in comments and test names | none | **ratcheted** (new, AW-13) |
| README identifiers, paths and test names resolve | none | **enforced** (new, AW-11) |
| A ticked plan item contains no `partial:` or `untested` | none | **enforced** (new, AW-37) |
| No include path into another component's `tests/` or `examples/` | none | **ratcheted** (new, AW-24) |
| Every public header opens with a comment; a new public type has one | none | **enforced** for new code, reported for old (AW-9, AW-16) |
| Byte budget for `CLAUDE.md`, `PLAN.md`, each skill | none | **enforced** (new, AW-38) |
| Read with Read, not `sed -n` or `cat` | prose, not followed | **delete**, or keep only "don't print whole files" as advice |
| Never `sleep N; cat log` | prose, not followed | fix the tool instead: see R-5 |
| Don't filter `check.py` output | prose | advice; one line |
| Use `check.py list`, don't guess names | prose, partly followed | advice; put the reminder in the tools' error messages (R-4) |
| The architectural rules ("easy to break") | prose | keep as the core of the root file; each names its check where one exists |
| Quality bar, "implemented means", scope belongs to the owner | prose | keep in `plan/rules.md`, the one home; `CLAUDE.md` keeps one line and the pointer |

Research caution: keep the enforced set small enough to maintain. The list above adds
seven checks, all of them text scans that run in seconds and need no build.

## R-2. Restructure `CLAUDE.md` into a map, scoped rules and skills

`CLAUDE.md` has grown every day and is past its last trim. A third of it applies to a
minority of sessions (toolchain detail, the tier descriptions that `tools/README.md`
repeats, measuring, soaks), and its "Current state" paragraph restates `PLAN.md`.

**Root `CLAUDE.md`, about 120 lines**, in this order:

1. What this is (5 lines) and where the state is (3 lines: `PLAN.md` is the status;
   `tools/ci.sh status outer` says what is left).
2. **The map** (25 lines): the top-level directories, one line each; the component
   shape; the six lookups an agent needs most (`tools/check.py list WORD`; the README
   `## Files` section; `libraries/README.md` "Names that differ"; `hal/README.md`
   device table; `compliance.py show SPEC REGEX`; `design/decisions/README.md`).
3. **The invariants** (the current "Architectural rules that are easy to break",
   tightened to about 35 lines, each with the tool that checks it or "not checked").
4. **How to build and test** (the command table, 20 lines; the three tiers as three
   lines).
5. **Working rules that apply everywhere** (15 lines): read the header before calling;
   Edit and Write for files; done means gated; scope belongs to the owner; commit per
   unit of work; when inserting a declaration, keep the comment above on its subject.
6. **Which document wins** (5 lines): checked data, then `plan/rules.md`, then this
   file, then skills and scoped rules, then directory READMEs.
7. **Lookup-only documents** (5 lines): matrices, decision records, `plan/history.md`,
   `plan/done/`, `plan/reviews/`: query them, don't read them through.

**Path-scoped rules** in `.claude/rules/`, each with a `paths:` list so it loads when a
file there is read (Claude Code supports this; a nested `CLAUDE.md` in the directory is
the alternative and loads the same way):

| File | Paths | Content |
|---|---|---|
| `headers.md` | `**/include/**` | The header rule of R-3; the declarations-plus-`detail/` pattern for templates over 600 lines; "must outlive" on borrows; names and units in config fields; named constants |
| `tests.md` | `**/tests/**`, `**/fuzz/**`, `**/benchmarks/**` | One behaviour per case; names are sentences with no ids; scenarios record and cases check; the shared helpers and where they are; a fake used twice moves to `testing/` |
| `drivers.md` | `hal/**` | Register access style; barriers come from `machine`; bounded waits; what a register model must state; the device-model naming rule |
| `protocols.md` | `libraries/net/**`, `libraries/security/**` | Sans-I/O core plus driver; time is an argument; RFC citations carry the RFC number; matrix rows move with the code; limits are refused, not truncated |
| `compositions.md` | `examples/**`, `platforms/**` | Image and twin share one composition class; variant macros are declared; where a board build is defined; the build table |
| `cmake.md` | `**/CMakeLists.txt`, `cmake/**` | Pointer to `cmake/README.md`; registry steps; labels |
| `readme.md` | `**/README.md`, `**/CHANGELOG.md` | The fixed section set; what is and is not in a README; history goes to the CHANGELOG |
| `plan.md` | `plan/**`, `PLAN.md` | A tick is a claim and a test name; gaps are sub-items; "Last updated" is a date; ad-hoc branches don't touch phase files |
| `toolchain.md` | `cmake/toolchains/**`, `tools/image-builder/**`, `platforms/**` | The compiler paths and UEFI build notes now in `CLAUDE.md` (the host-compiler warning, four lines, stays in the root because a wrong `clang` breaks any session) |

**Skills** take the procedures: `measure` (quiet machine, `ab.py`, soaks, long jobs and
`wait.py`), and the new ones in R-7.

What must not happen is a move that keeps every sentence. The point of the split is
that each file is short enough to be read and specific enough to be acted on, and each
rule exists once.

## R-3. The comment rule, as text

For `headers.md` and the `new-library` skill:

> **Comments.** A comment says what the code cannot: who owns and frees, what must
> outlive what, valid states and ranges, units, what each failure means, which context
> may call it (core, interrupt, coroutine), the reason for a choice that looks odd, and
> the specification clause implemented (with the RFC number when the file implements
> more than one).
>
> - Every public header opens with a comment: what it is, its contract, its sources.
> - Every public class, struct, enum and concept with a body has a line saying what it
>   is for.
> - Every public function that is not a one-line accessor states its contract, or the
>   header comment does and the declaration points to it.
> - Every data member that holds state across calls says what it holds and who changes
>   it. Flags that combine get a line saying which combinations are legal.
> - A table, constant or format that another file must match names that file, at both
>   ends.
> - A comment states the rule as it is now. It does not name a review, a finding, a
>   phase, a date or a branch, does not say what the code used to do, and does not
>   promise future work. Those go in the commit message, the CHANGELOG or the plan.
>   A decision number is allowed: it is the reason.
> - Prose names a constant; it does not repeat the constant's value.
> - When you insert a declaration, check that the comment above the insertion point
>   still sits on its subject.
> - When behaviour changes, grep the callers' comments and the README for the old
>   statement.

## R-4. Make the tools say what to do next

The cheapest way to deliver a rule is in the failure message of the check that enforces
it: it arrives when it is needed and costs no standing context
([chapter 1](01-research.md), P9). Today's messages name the problem. Each should also
give the remedy and one example path:

- `check_release.py`: "README has no `## Files`: add one list item per file under
  `include/` and `src/` (`- \`include/vtr/x/y.hpp\`: what lives there`); see
  `hal/ti/README.md`."
- size check: "over 1,000 lines: split along the `// ---` banners into
  `detail/<concern>.hpp` as `libraries/net/http/include/vtr/http/server.hpp` does."
- comment lint: "comment cites review id `P9T-3`: state the rule; put the id in the
  commit message."
- `check.py test` on an unknown test name: "no test `foo_test`; `tools/check.py list foo`
  finds: ...".
- the shell-edit hook already does this ("Change repository files with Edit"), and it
  is the one rule the transcripts show working.

## R-5. Hooks and tool fixes

Keep the hook set small. Three changes:

1. **`tools/wait.py`** caused 176 of the 241 Bash timeouts by waiting longer than the
   shell allows. Cap its wait below the Bash limit and exit 0 with "still waiting; run
   again" (or document that it must be started with `run_in_background`).
2. **A `PostToolUse` hook on Edit and Write** that runs the text lints of R-1 on the one
   file just changed (review ids in comments, a comment stranded above the wrong
   declaration, the size ratchet) and prints at most three lines. It gives the feedback
   at the edit, where it is cheap to act on, instead of at the gate. It must run in
   well under a second and stay silent when clean.
3. **The worktree Read-before-Edit difference** caused 61 errors. It is harness
   behaviour, so the fix is in the brief: `vtr-worker.md` says it in a bullet half way
   down; move it to the first line of "Before you start".

Not recommended: hooks that block on judgment (comment quality, naming). Those belong to
review.

## R-6. The `new-library` skill

It is read whole more than any other document (22 whole reads) and it is the main
vector by which conventions spread, so its defects multiply.

1. **Fix the exemplars.** It says "copy the shape of `libraries/net/dhcp/README.md`"
   and names `dhcp`, `http` and `virtio` as neighbours. None has `## Files`; `dhcp`
   opens with the long paragraph the skill forbids and carries review ids and dates;
   `dhcp` is also the coroutine-template shape the skill's own "sans-I/O" line rules
   out. Name one current exemplar per kind, and keep them current as part of upkeep:

   | Kind | Exemplar today |
   |---|---|
   | Small device driver with a register model | `hal/ti` |
   | Protocol with timers (sans-I/O core plus driver) | `libraries/net/ntp` (`engine.hpp`) or `quic` |
   | Header-only template with split bodies | `libraries/net/http` (`server.hpp` plus `detail/`) |
   | Compiled library with split sources | `libraries/net/http2` |
   | Numerical library | `libraries/time/servo` |
   | Board composition shared with its twin | `examples/web-app/rpi_app.hpp` with `platforms/rpi-3b` |

2. **Split it.** Keep the layout, registration, gates and docs steps (about 110 lines).
   Move the three domain checklists (wire protocols, numerical, audio) to reference
   files beside `SKILL.md`, one level deep, each loaded when the work is of that kind.
   Add a fourth for drivers.
3. **Add a conventions section**: the "suggested standard" column of AW-25, as one
   table.
4. **Add the structural rules** this review found missing: sans-I/O with time as an
   argument; a header over 600 lines is declarations; before the second library of a
   family, extract what the first has; the commit that adds a second implementation of
   a concept updates the concept's header and contract suite; a copied block carries
   "mirrored in `<path>`" until it is extracted.
5. **Add a "test helpers" list** with paths, and "search it before writing a fake,
   a byte pattern, a run loop or an RNG".
6. **README template**: the fixed section set and order; `Names:` line; `## Files`
   covering `detail/` and `src/`; links to its compliance matrices; Verification of at
   most fifteen lines, with mutation specs in `tests/mutations.json`. This resolves the
   conflict with `vtr-worker.md`.
7. **The `KIND` list** is missing `platform` and `tool`; say that the registry's
   `native` is `KIND machine` plus platforms.

## R-7. The `adversarial-review` skill

It is good at what it does and its questions are specific. Add to its close-out:

- "What did you have to work out from several call sites that no comment told you?
  Each is a finding (an unwritten contract)."
- "Which sentences of each concept's comment does no shared contract case cover?"
- "When a finding changes what a function is understood to do, list its callers whose
  comments repeat the old belief."
- "Add the report's row to `plan/reviews/README.md`" (20 of 44 reports are missing), or
  better, generate that index.
- "Comments and READMEs you checked against the code and found wrong go in a table."
  The area notes of this review show the format.

## R-8. New skills

| Skill | Why | Content |
|---|---|---|
| `upkeep` | Clean-up is nobody's task today, and the research says it must be continuous and done by a fresh context | The pass in [chapter 10](10-degradation.md): which scans to run, the order of fixes, pure-move commits, what to report |
| `add-board` | Adding a board composition is the task with the most scattered knowledge (213 KB of reading; three CMake files; macros; the twin) | The steps, the files touched, the registry entries, the build-table row, the twin, the acceptance test |
| `merge-worker` | The lead's merge procedure lives in a memory file and in habit: renumber decisions, regenerate indexes, tick upkeep items a worker completed, run `outer` | The checklist; "what did this branch copy, and from where" from the worker's report |
| `session-review` | `tools/sessions/digest.py` exists and the statistics of chapter 8 are cheap | How to produce the four trend numbers and read a session's timeline |

## R-9. `vtr-worker.md`

1. First line of "Before you start": "You are in a worktree: Read a file before you
   Edit or Write it."
2. Bound the reading: "Read your plan item, the README and main header of the
   component you change, and the one exemplar of its kind. Decision records and
   matrices are lookups: read the cited section, or `compliance.py show`."
3. Mutations: record them in `tests/mutations.json`, not the README.
4. Add to the report: "what you copied or adapted from another component, with paths"
   (so the lead can place the "mirrored in" notes or queue the extraction), "shared
   index files you edited", and "upkeep items your work completes".
5. Add to the brief the lead writes: which other workers are running and in which
   directories. Parallel workers re-deriving the same helper is the main source of
   AW-17 and AW-26, and a worker cannot see a sibling's worktree.
6. "Record findings that you leave open there too" stays; add "as unticked sub-items,
   never as `partial:` text under a tick".

## R-10. Memory

Memory holds the owner's standing directions, and two things about it cost agents:

- `owner-delegations.md` is a dated log in which entries supersede each other ("don't
  take the 'through M5' goal as still active", then "the owner set the goal again",
  twice more). A session must replay it to learn the current state. Rewrite it as the
  current rule set with one line of history.
- One memory conflicts with the repository: the memory says of ad-hoc sessions "decide
  and record; don't end with open questions for the owner", and
  `plan/adhoc/README.md` says "Questions for the owner go in it, and the session asks
  them too".
- A direction every agent must follow belongs in the repository, where it is versioned
  and reviewed. Memory is the right place for the owner's preferences and for facts
  about the machine. `CLAUDE.md` says "standing directions go to memory when given";
  amend it to "and into the repository's rules when they bind every session".

## R-11. Small corrections found on the way

- `CLAUDE.md`'s preset list omits `linux-fma`.
- `CLAUDE.md`'s invariants cite phases ("Multicore (Phase 7) must be additive", "before
  Phase 14"): state the rule without the phase.
- `plan/rules.md` cites `research/protocols/peers.md`, which does not exist.
- `plan/rules.md`'s status vocabulary should be the tool's (`met` is the word in use
  in 1,321 rows; `implemented` in none).
- `design/decisions/README.md`'s definition of "accepted" contradicts `plan/rules.md`.
- `tools/README.md` opens with two paragraphs about ctest labels before the command
  table; the table should come first.

## What not to do

- Do not add these recommendations to `CLAUDE.md` as more bullets. That is the
  mechanism by which it reached 24.7 KB.
- Do not generate an overview of the repository with a model and load it. The one
  controlled study found that generated context files raise cost by about 20% and do
  not help agents find files sooner.
- Do not mandate a comment on every function (chapter 4, section 4.3).
- Do not take the restructure on faith. Measure it: chapter 8's four numbers before
  and after, on comparable sessions.
