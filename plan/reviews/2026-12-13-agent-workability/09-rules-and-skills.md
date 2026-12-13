# 9. Rules, skills, agents and hooks: what to change

The instruction system today: `CLAUDE.md` (337 lines, 24.7 KB, loaded in every
session), three skills (`new-library` 197 lines, `debug-network` 87,
`adversarial-review` 83), one agent definition (`vtr-worker`, 74 lines), two Bash hooks
(no shell edits, no conflict markers), `plan/rules.md` (135 lines) and ten memory files
on the owner's machine. This chapter says what to change, with draft text where a
change is small. Each proposal names its backlog item in
[chapter 12](12-recommendations.md).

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

Two principles follow, and the rest of the chapter applies them:

- **Every rule has a stated enforcement** (R-1).
- **Every rule has one home** (R-2). Other documents link to it and do not restate it.

## R-1. Give every rule one of three states (C1)

Today every rule is prose with the same weight. Sort them:

| State | Meaning | Where it lives |
|---|---|---|
| **Enforced** | A hook, lint, check or the compiler fails, with no exception list | The tool. Prose is one line naming the tool. |
| **Ratcheted** | Today's violations are recorded; the record may only shrink; a new violation fails | The tool and its exception file |
| **Advice** | Judgment an agent applies when relevant; nobody claims it always holds | A skill or a path-scoped rule file, read on demand |

A rule that fails for new code and reports old code is a ratchet. This review uses
"enforced" only for a check with no exceptions.

Where each check runs, so that "fails" means the same thing everywhere:

| Runner | When | Checks |
|---|---|---|
| `tools/check.py lint` | per changed file; `gate` runs it; the edit hook of R-5 runs a subset | text scans of source files |
| `check_release.py` | `gate` and `ci.sh release` | README and CHANGELOG fields |
| `tools/ci.sh deps` | outer tier, whole tree | dependency rules and whole-tree document checks |

Proposed state of the current rules and of the new ones:

| Rule | Today | Proposed | Runner | Item |
|---|---|---|---|---|
| Dependency direction; OS headers only in `hal/` | enforced (check-deps) | keep; delete the three prose copies of the lists | deps | C2 |
| No shell edits; no conflict markers | enforced (hooks) | keep | hook | |
| A test that runs no case fails; a skip is not a pass | enforced (harness) | keep | | |
| File and function size | soft warning | **ratcheted** | lint | B3 |
| `## Files` in READMEs | check with 33 exemptions | **ratcheted**, compared with the directory both ways | release | B2 |
| A component has a row in its parent README | none | **enforced** | deps | B1 |
| No review ids, phases or dates in comments and test names | none | **ratcheted** | lint | B4 |
| README identifiers, paths and test names resolve; `Names:` line; matrix links | none | **enforced** once the wrong ones are fixed | release | B5 |
| Anchors resolve | files only | **enforced** | deps | B6 |
| A ticked plan item contains no `partial:` or `untested` | none | **enforced** once existing ones are converted | deps | B7 |
| No include path into another component's `tests/`, `examples/`, `fuzz/` or `detail/` | none | **ratcheted** | deps | B8 |
| A public header opens with a comment; a public type has a line | none | **ratcheted** | lint | B9 |
| Byte budget for `CLAUDE.md`, `PLAN.md`, each skill | none | **enforced** | deps | B11 |
| A public header over about 400 lines is not mostly bodies | none | **ratcheted** | lint | B14 |
| Names by reach; outputs named `out`; const-correct parameters | none | **ratcheted** | lint, tidy | B15 |
| A comment sits on its subject | none | **enforced** | lint | B16 |
| Read with Read, not `sed -n` or `cat` | prose, not followed | **delete**; keep "don't print whole files" as advice | | C1 |
| Never `sleep N; cat log` | prose, not followed | fix the tool instead (R-5) | | C9 |
| Don't filter `check.py` output | prose | advice; one line | | C1 |
| Use `check.py list`, don't guess names | prose, partly followed | advice; the reminder goes in the tools' error messages (R-4) | | B17 |
| The architectural rules ("easy to break") | prose | keep as the core of the root file; each names its check or says "not checked" | | C2 |
| Quality bar, "implemented means", scope belongs to the owner | prose in two files | `plan/rules.md` is the home; `CLAUDE.md` keeps one line and the pointer | | C2 |

Research caution: keep the checked set small enough to maintain. Every check above is
a text scan that runs in seconds and needs no build, except the clang-tidy options of
B15. Each new check's failure message carries its remedy (R-4).

## R-2. Restructure `CLAUDE.md` into a map, scoped rules and skills (C2)

`CLAUDE.md` has grown every day and is past its last trim. A third of it applies to a
minority of sessions (toolchain detail, the tier descriptions that `tools/README.md`
repeats, measuring, soaks), and its "Current state" paragraph restates `PLAN.md`.

**Root `CLAUDE.md`, about 120 lines**, in this order:

1. What this is (5 lines) and where the state is (3 lines: `PLAN.md` is the status;
   `tools/ci.sh status outer` says what is left).
2. **The map** (25 lines): the top-level directories, one line each; the component
   shape; the lookups an agent needs most (`tools/check.py list WORD`;
   `tools/check.py outline COMPONENT`; a README's `## Files` section;
   `libraries/README.md` "Names that differ"; the device table in `hal/README.md`;
   `compliance.py show SPEC REGEX`; `design/decisions/README.md`).
3. **The invariants** (the current "Architectural rules that are easy to break",
   tightened to about 35 lines, each with the tool that checks it or "not checked", and
   without phase numbers). They stay here because they must be loaded in every session.
4. **How to build and test** (the command table, 20 lines; the three tiers as three
   lines).
5. **Working rules that apply everywhere** (15 lines): read the header before calling;
   Edit and Write for files, and Read first in a worktree; done means gated; scope
   belongs to the owner; commit per unit of work.
6. **Which document wins** (5 lines): checked data, then `plan/rules.md`, then this
   file, then skills and scoped rules, then directory READMEs.
7. **Lookup-only documents** (5 lines): matrices, decision records, `plan/history.md`,
   `plan/done/`, `plan/reviews/`: query them, don't read them through.

**Path-scoped rules** in `.claude/rules/`, each with a `paths:` list so that it loads
when a file there is read (Claude Code supports this; a nested `CLAUDE.md` in the
directory is the alternative and loads the same way). Each rule in this review has
exactly one of these as its home:

| File | Paths | Content | Findings |
|---|---|---|---|
| `code.md` | `**/*.hpp`, `**/*.cpp` | The code rule of R-3: comments, names, outputs, constants, limits | AW-9 to AW-15, AW-31, AW-43, AW-44 |
| `headers.md` | `**/include/**` | Declarations and contracts in the public header, template bodies in `detail/`, non-template bodies in `src/`, past about 400 lines and half bodies; what `detail/` means; a public member for one caller says so; a public class is not in `namespace detail`; a borrow says "must outlive" | AW-19, AW-23, AW-42 |
| `tests.md` | `**/tests/**`, `**/fuzz/**`, `**/benchmarks/**` | One behaviour per case; names are sentences with no ids; scenarios record and cases check; the list of shared helpers and their paths; a fake used by a second component moves to `include/vtr/<name>/testing/` | AW-4, AW-24, AW-26, AW-30 |
| `drivers.md` | `hal/**` | Register access through typed fields; barriers come from `machine`; bounded waits; what a register model must state; device models are `<dev>_model` | AW-18, AW-25 |
| `protocols.md` | `libraries/net/**`, `libraries/security/**` | Sans-I/O core plus driver, time as an argument, with `ntp/engine.hpp` as the example; RFC citations carry the RFC number; matrix rows are updated in the commit that splits or renames the function they cite | AW-8, AW-20 |
| `compositions.md` | `examples/**`, `platforms/**` | Image and twin share one composition class; `platforms/<board>/CMakeLists.txt` defines a board's builds and the application source stays in `examples/`; the twin is `examples/<app>/sim/`; a variant macro is declared in the README's build table and never changes a constant in a shared header | AW-3, AW-4, AW-22 |
| `cmake.md` | `**/CMakeLists.txt`, `cmake/**` | Pointer to `cmake/README.md`; registry steps; labels | AW-7 |
| `readme.md` | `**/README.md`, `**/CHANGELOG.md` | The fixed section set and order; a README describes what is and points at headers instead of listing the API; history goes to the CHANGELOG; Verification is a summary of at most fifteen lines, with evidence in `tests/README.md` | AW-11, AW-27 |
| `plan.md` | `plan/**`, `PLAN.md` | Pointer to `plan/rules.md` for what a tick means; "Last updated" is a date; index tables are one short line per entry, sorted; ad-hoc branches don't touch phase files | AW-32, AW-37, AW-38 |
| `toolchain.md` | `cmake/toolchains/**`, `tools/image-builder/**`, `platforms/**` | The compiler paths and UEFI build notes now in `CLAUDE.md` (the host-compiler warning, four lines, stays in the root because a wrong `clang` breaks any session) | |

**Skills** take the procedures: the three that exist, and the five of R-8.

**`plan/rules.md`** stays the home of what "done" and "implemented" mean, and of the
policies that bind every phase; the additions this review proposes to it are item C8.

What must not happen is a move that keeps every sentence. The point of the split is
that each file is short enough to be read and specific enough to be acted on, and that
each rule exists once. The `new-library` skill and `vtr-worker.md` link to the rule
files; they do not repeat them.

## R-3. The code rule, as text (C3)

For `.claude/rules/code.md`. It collects what chapters 4, 6 and 13 ask of source code.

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
>   ends. A block copied from another component says "mirrored in `<path>`: change
>   both" until it is extracted.
> - A comment states the rule as it is now. It does not name a review, a finding, a
>   phase, a date or a branch, does not say what the code used to do, and does not
>   promise future work. Those go in the commit message, the CHANGELOG or the plan.
>   A decision number is allowed: it is the reason.
> - Prose names a constant; it does not repeat the constant's value.
> - When you insert a declaration, check that the comment above the insertion point
>   still sits on its subject.
> - When behaviour changes, grep the callers' comments and the README for the old
>   statement.
>
> **Names.** A name is as long as its reach. One letter is fine for a loop index, for a
> symbol taken from a cited formula or specification, and for a local used within about
> ten lines. A parameter in a public declaration, a data member, and a local that is
> still in use thirty lines on, or across a `co_await`, gets a word. Within one function
> a letter means one thing. Do not use `l`. Before naming a public type, run
> `tools/check.py list NAME`.
>
> **Outputs.** Return results by value (`result<T>`, `std::optional`). Where an
> out-parameter is needed, name it `out` or `out_<what>`; a buffer to fill is `out`.
> A parameter that is not written is `const`.
>
> **Constants and limits.** A literal with a physical meaning or more than six
> significant digits is a named constant with its unit and source. Config fields carry
> units in their names (`fast_seconds`). Structs of several numbers use designated
> initializers. A limit is a named constant, and a value over it is refused, not
> truncated; if clamping is intended, the field's comment gives the maximum.

Not in the rule, on purpose: a comment on every function (chapter 4, section 4.3), and
an `/* out */` marker at declarations (chapter 13, section 13.3).

## R-4. Make the tools say what to do next (B17)

The cheapest way to deliver a rule is in the failure message of the check that enforces
it: it arrives when it is needed and costs no standing context
([chapter 1](01-research.md), P9). Today's messages name the problem. Each should also
give the remedy and one example path:

- `check_release.py`: "README has no `## Files`: add one list item per file under
  `include/` and `src/` (`- \`include/vtr/x/y.hpp\`: what lives there`); see
  `hal/ti/README.md`."
- size check: "over 1,000 lines: split along the `// ---` banners, one concern per
  file, and leave a comment saying where each part went, as `libraries/net/tcp/src/`
  does."
- header check (B14): "public header is 1,719 lines and 74% function bodies: keep
  declarations and contracts here, move template bodies to `detail/` and non-template
  bodies to `src/`, as `libraries/net/http/include/vtr/http/server.hpp` does."
- comment lint: "comment cites review id `P9T-3`: state the rule; put the id in the
  commit message."
- `check.py test` on an unknown test name: "no test `foo_test`; `tools/check.py list foo`
  finds: ...".
- the shell-edit hook already does this ("Change repository files with Edit"), and it
  is the one rule the transcripts show working.

## R-5. Hooks and tool fixes

Keep the hook set small. Three changes:

1. **`tools/wait.py`** (C9) caused 176 of the 241 Bash timeouts by waiting longer than
   the shell allows. Cap its wait below the Bash limit and exit 0 with "still waiting;
   run again".
2. **A `PostToolUse` hook on Edit and Write** (B13) that runs the `lint` text scans on
   the one file just changed (B3, B4, B14, B16) and prints at most three lines. It
   gives the feedback at the edit, where it is cheap to act on, instead of at the gate.
   It must run in well under a second and stay silent when clean.
3. **The worktree Read-before-Edit difference** caused 61 errors. It is harness
   behaviour, so the fix is in the brief: `vtr-worker.md` says it in a bullet half way
   down; move it to the first line of "Before you start" (C5).

Not recommended: hooks that block on judgment (comment quality, naming). Those belong to
review.

## R-6. The `new-library` skill (C4)

It is read whole more than any other document (22 whole reads) and it is the main
vector by which conventions spread, so its defects multiply.

1. **Fix the exemplars.** It says "copy the shape of `libraries/net/dhcp/README.md`"
   and names `dhcp`, `http` and `virtio` as neighbours. None has `## Files`; `dhcp`
   opens with the long paragraph the skill forbids and carries review ids and dates;
   `dhcp` is also the coroutine-template shape the skill's own "sans-I/O" line rules
   out. Name one current exemplar per kind, and keep them current as part of upkeep:

   | Kind | Exemplar |
   |---|---|
   | Small device driver with a register model | `hal/ti` |
   | Protocol with timers (sans-I/O core plus driver) | `libraries/net/ntp` |
   | Header-only template with split bodies | `libraries/net/http` (`server.hpp` plus `detail/`) |
   | Compiled library with split sources | `libraries/net/http2` |
   | Numerical library | `libraries/time/servo` |
   | Board composition shared with its twin | `examples/web-app/rpi_app.hpp` with `platforms/rpi-3b` |

   An exemplar must itself pass every check of R-1 with no exception entry; bring the
   six to that state first.
2. **Split it.** Keep the layout, registration, gates and docs steps (about 110 lines).
   Move the three domain checklists (wire protocols, numerical, audio) to reference
   files beside `SKILL.md`, one level deep, each loaded when the work is of that kind.
3. **Add a conventions reference file**: the "suggested standard" column of AW-25, as
   one table (errors, config and `valid()`, `stats()`, fixture and file names, fuzz
   corpus directory).
4. **Add two steps to the procedure**: before writing the second library of a family,
   list what the first already has and extract it first (AW-17); before naming a
   public type, run `tools/check.py list NAME` (AW-5).
5. **Link, don't restate.** The rules for source, headers, tests, drivers, protocols
   and READMEs are the scoped rule files of R-2. The skill names them and says they
   load on their own when a file of that kind is opened.
6. **README template**: the fixed section set and order; the `Names:` line; `## Files`
   covering `detail/` and `src/`; links to its compliance matrices; Verification as a
   summary, with mutation specs in `tests/mutations.json` and evidence in
   `tests/README.md`. This resolves the conflict with `vtr-worker.md`.
7. **The `KIND` list** is missing `platform` and `tool`; say that the registry's
   `native` is `KIND machine` plus platforms.

## R-7. The `adversarial-review` skill (C6)

It is good at what it does and its questions are specific. Add to its close-out:

- "What did you have to work out from several call sites that no comment told you?
  Each is a finding (an unwritten contract)."
- "Which sentences of each concept's comment does no shared contract case cover?"
- "When a finding changes what a function is understood to do, list its callers whose
  comments repeat the old belief."
- "Does a matrix row cite a function that only dispatches to the one holding the
  rule?"
- "Comments and READMEs you checked against the code and found wrong go in a table."
  The area notes of this review show the format.

Its step "add the report's row to `plan/reviews/README.md`" (20 of 44 reports are
missing one) is replaced by generating that index (B10).

## R-8. New skills (C7)

| Skill | Why | Content |
|---|---|---|
| `upkeep` | Clean-up is nobody's task today, and the research says it must be continuous and done by a fresh context | The pass in [chapter 10](10-degradation.md): which scans to run, the order of fixes, pure-move commits, what to report |
| `merge-worker` | The lead's merge procedure lives in a memory file and in habit | The checklist: renumber decisions, regenerate indexes, tick upkeep items the worker completed, read "what did this branch copy, and from where" in the worker's report, run `outer` |
| `add-board` | Adding a board composition is the task with the most scattered knowledge (213 KB of reading; three CMake files; macros; the twin) | The steps, the files touched, the registry entries, the build-table row, the twin, the acceptance test |
| `session-review` | `tools/sessions/digest.py` exists and the statistics of chapter 8 are cheap | How to produce the four trend numbers and read a session's timeline |
| `measure` | Benchmarks, soaks and long jobs apply to few sessions and take four bullets of `CLAUDE.md` today | Quiet machine, `ab.py`, soaks, background jobs and `wait.py` |

## R-9. `vtr-worker.md` (C5)

1. First line of "Before you start": "You are in a worktree: Read a file before you
   Edit or Write it."
2. Bound the reading: "Read your plan item, the README and main header of the
   component you change, and the one exemplar of its kind. To learn a library you are
   not changing, run `tools/check.py outline`. Decision records and matrices are
   lookups: read the cited section, or `compliance.py show`."
3. Mutations: record them in `tests/mutations.json`, not the README.
4. Add to the report: "what you copied or adapted from another component, with paths"
   (so the lead can place the "mirrored in" notes or queue the extraction), "shared
   index files you edited", "decision records you added", and "upkeep items your work
   completes".
5. Add to the brief the lead writes: which other workers are running and in which
   directories. A worker cannot see a sibling's worktree, which is the likely source of
   much of AW-17 and AW-26.
6. "Record findings that you leave open there too" stays; add "as unticked sub-items,
   never as `partial:` text under a tick".

## R-10. Memory (C10)

Memory holds the owner's standing directions, and three things about it cost agents:

- `owner-delegations.md` is a dated log in which entries supersede each other ("don't
  take the 'through M5' goal as still active", then "the owner set the goal again",
  twice more). A session must replay it to learn the current state. Rewrite it as the
  current rule set with one line of history.
- One memory conflicts with the repository: the memory says of ad-hoc sessions "decide
  and record; don't end with open questions for the owner", and
  `plan/adhoc/README.md` says "Questions for the owner go in it, and the session asks
  them too". Decide which holds and change the other.
- A direction every agent must follow belongs in the repository, where it is versioned
  and reviewed. Memory is the right place for the owner's preferences and for facts
  about the machine. `CLAUDE.md` says "standing directions go to memory when given";
  amend it to "and into `plan/rules.md` when they bind every session".

## R-11. Small corrections found on the way (C15)

- `CLAUDE.md`'s preset list omits `linux-fma` (in A1, since it is a falsehood today).
- `CLAUDE.md`'s invariants cite phases ("Multicore (Phase 7) must be additive", "before
  Phase 14"): state the rule without the phase.
- `plan/rules.md` cites `research/protocols/peers.md`, which does not exist (A1).
- `plan/rules.md`'s status vocabulary should be the tool's (`met` is the word in use
  in 1,321 rows; `implemented` in none) (C8).
- `design/decisions/README.md`'s definition of "accepted" contradicts `plan/rules.md`
  (A4).
- `tools/README.md` opens with two paragraphs about ctest labels before the command
  table; the table should come first.

## What not to do

- Do not add these recommendations to `CLAUDE.md` as more bullets. That is the
  mechanism by which it reached 24.7 KB. The corrections in A1 replace wrong text in
  place; everything else waits for the restructure, and the byte budget (B11) holds
  the result.
- Do not generate an overview of the repository with a model and load it. The
  controlled study that tested this found that generated context files raise cost by
  about 20% and do not help agents find files sooner; whether hand-written ones help
  is contested ([chapter 1](01-research.md), section 4.1).
- Do not mandate a comment on every function (chapter 4, section 4.3).
- Do not take the restructure on faith. Measure it: chapter 8's four numbers before
  and after, on comparable sessions (E2).
