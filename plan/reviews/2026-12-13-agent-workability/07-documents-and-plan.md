# 7. The documents and the plan as an agent's map

The full audit, with its scripts' results and tables, is
[areas/08-docs-plan.md](areas/08-docs-plan.md). This chapter gives its conclusions and
what they mean for workability. Its one-line result: **everything a script checks is
true, and everything kept by hand has fallen behind.**

## What is sound

| Checked by a script | Result |
|---|---|
| Relative Markdown links | 795 of 795 resolve |
| Version in CMake, README and CHANGELOG | agrees for 106 of 106 components (98 under `libraries/` and `hal/`, 8 platforms) |
| Test names cited in the 49 compliance matrices | 1,895 of 1,895 exist |
| Tools, subcommands and flags named in `CLAUDE.md`, the skills and `vtr-worker.md` | all exist |
| `cmake/registry.json` against the component directories under `libraries/` and `hal/` | 98 of 98 |
| Decision records against their index | every status agrees, no row missing |
| README sections `Verification` and `Not supported`, same 98 | 98 of 98 |

This is a strong base and it is unusual. It is also the evidence for the main
recommendation of this review: the hand-kept documents should be moved, one by one,
into the checked set.

## Findings

### AW-34. Half of the decision records are `proposed`, and the documents define acceptance two ways (high)

Records 0041 to 0091, 40 of 80, are `proposed`. They cover IPv6, the crypto contracts,
X.509, TLS, HTTP/2, storage, QUIC, USB, SD and xHCI. M4 was declared on top of three of
them. `design/decisions/README.md` says a decision is accepted "when it is committed
with the code or plan change that relies on it"; `plan/rules.md`, `CLAUDE.md` and
`vtr-worker.md` say a record is a proposal until the owner accepts it. By the first
definition all forty are accepted; by the second none is, and nothing queues them for
the owner.

For an agent this erases the difference between a settled design and one it may
reopen. A fresh session that reads "decision 0047 (proposed)" behind the TLS record
layer is entitled to redesign it.

*Recommendation.* Three parts (A4):

- The owner accepts the forty in bulk, or names the few in doubt.
- One definition of acceptance, the owner's ("a proposal until the owner accepts
  it"), stated in `plan/rules.md`; the decisions README drops its own and points
  there.
- A queue, so that this does not recur: the generated decisions index (B10) lists the
  records still `proposed`, and the lead's end-of-session report names the ones it
  added. A record that code on `main` depends on should not stay `proposed` past the
  next milestone.

### AW-35. `design/architecture.md` is a 1,074-line draft that does not say where it is overridden (high)

Its header promises a pointer wherever a decision overrides it. It has one. Of ten
statements sampled, eight are superseded with no marker: the directory layout, the
platform names, the phase numbering (its "Phase 7" is crypto; `PLAN.md`'s is multicore),
a list of "open decisions" that six records have since settled. `CLAUDE.md` names the
file in its first section. An agent that opens it to understand the design is misled
on most of what it reads.

*Recommendation.* Do not maintain 106 KB of prose. Head it with a table: each section
marked "still governs", "superseded by decision NNNN" or "historical, see `PLAN.md`".
Replace sections 16, 18 and 19 (roadmap, layout, open decisions) with pointers (A6).
Then write the short document the repository lacks: an `ARCHITECTURE.md` of one or two
screens that names the five or six concepts everything is built on (lease, operation,
executor, stream and packet device, sans-I/O core, composition root), shows how the
layers and the three build shapes fit, and states the absences as facts ("nothing in
`libraries/` includes an OS header"; "no protocol core awaits"). The research supports
exactly this shape and no larger ([chapter 1](01-research.md), P19; C11). The
invariants as rules stay in `CLAUDE.md`, because they must be loaded in every session;
`ARCHITECTURE.md` explains the structure they protect and links to them, and does not
restate them.

### AW-36. The same rule is written in up to five places, and nine have diverged (high)

The audit tabulates seventeen rules stated in more than one of `CLAUDE.md`, the skills,
`vtr-worker.md`, `plan/rules.md`, `tools/README.md` and the directory READMEs. At least
nine differ in meaning. Examples:

- Where OS headers and inline assembly may appear: `CLAUDE.md` and the skill say `hal`
  and `platforms`; `hal/README.md` adds `examples`; `design/dependency-rules.md` adds
  `tools`; the checker exempts `hal`, `platforms` and `tools`.
- Compliance status words: three vocabularies, in `plan/rules.md`, the compliance
  README and `compliance.py`. The word the rules define, `implemented`, is used in 0 of
  1,544 rows; `met` is used in 1,321.
- Where mutations are recorded: the skill says the commit message or the README; the
  worker file says the README.
- Named dependency rules: the design note lists 3; `rules.json` has 13.
- Large test files: `plan/rules.md` says split them; `tests/README.md` says they are
  not split.

No document says which wins. The pattern in every case is the same: where a JSON file
is the checked form, the prose copy is the one that drifted.

*Recommendation.* One home per rule, and a stated precedence: checked data
(`rules.json`, `registry.json`, `exceptions.json`, the tools' own vocabularies), then
`plan/rules.md`, then `CLAUDE.md`, then skills, then directory READMEs. A prose
document that describes a checked file points at it for the lists and does not repeat
them. [Chapter 9](09-rules-and-skills.md) gives the restructure (R-1 and R-2; C1, C2),
and `plan/rules.md` takes the one status vocabulary, the tool's (C8).

### AW-37. The plan files are turning into history, and a tick does not mean done (high)

- 54% of the text in the open phase files is ticked items. `phase-13b`, on the path to
  M5, is 47.7 KB with **no open item**: an agent told to read its phase file reads
  12,000 tokens of finished work. It was read 94 times.
- Checklist items have become evidence logs. 22 are over 1,000 characters; the longest
  is 5,644.
- About 45 of 247 ticked items contain "partial", "untested", "Open:" or "not yet" (a
  regex estimate; some are history of a gap since closed). Sampled, several are gaps
  still open under a tick: "Partial for the Pi boards" under a ticked "Each board
  composition passes"; "untested: the AArch64 TLS image". `plan/rules.md` reserves those
  words for work that is not `implemented`, so a ticked box cannot be trusted without
  reading its body, and `ci.sh status` cannot see it.
- `plan/upkeep.md` lists as open the splits of `tcp_test.cpp`, `tcp.cpp` and four more
  that merged on 2026-12-12. A session picking up "the next upkeep item" would start
  work that is done.

*Recommendation.* A rule, stated in `plan/rules.md` (C8), and three pieces of work:

- The rule: a ticked line carries the claim and the name of its test, nothing else.
  Evidence goes to the commit message or `plan/history.md`. A residual gap is its own
  unticked sub-item, so the open list is the truth. When a phase's items are all
  ticked, its body moves to `plan/done/` and a stub remains.
- Tick the finished items in `plan/upkeep.md` (A1).
- Turn the "partial" and "untested" text under existing ticks into unticked sub-items,
  and move `phase-13b`'s ticked body to `plan/done/` (A7).
- A check in `ci.sh deps`: a ticked item containing `partial:` or `untested` fails (B7).

### AW-38. Always-loaded and often-read documents regrow after every trim (medium)

`CLAUDE.md` was cut from 22.6 KB to 20.1 KB on 2026-12-11 and is 24.7 KB two days
later. `PLAN.md` was cut to 10 KB and is 15.4 KB; its "one short sentence" status cells
reach 262 characters and its "Last updated" line is a 13-line changelog again, after
once reaching 7,269 characters and being moved out. `CLAUDE.md`'s "Current state" is
one 2,938-byte paragraph that restates `PLAN.md`'s phase structure.

Trimming does not hold because the cause is untouched: each session's standing
instruction is to record what it did in these files, and nothing bounds them.

*Recommendation.* A byte budget for each, checked (`CLAUDE.md`, `PLAN.md`, each skill):
adding a line over budget means removing one (B11). `PLAN.md`'s "Last updated" becomes
a date (A8). "Current state" in `CLAUDE.md` becomes three lines and a pointer to
`PLAN.md`, as part of its restructure (C2).

### AW-39. A typical task is told to read more documentation than the TCP library has source (medium)

Following what `CLAUDE.md`, `vtr-worker.md` and the skills say to read before starting,
plus what those cite:

| Task | Documents | Bytes |
|---|---|---|
| Driver for a new SPI sensor | 2,699 lines | 187,955 |
| Fix a TCP retransmission bug | 2,118 lines | 186,628 |
| New board composition of the web app | 3,044 lines | 213,337 |

That is roughly 47,000 to 53,000 tokens before a source file is opened; the whole TCP
library is 143,842 bytes. Most of it is not about the task: a 22.9 KB virtio README
read as the "neighbour" of an SPI part, a 24 KB decision record for two lines about RTO
bounds, 50 KB of matrices when `compliance.py show 6298 retrans` returns the rows.
`vtr-worker.md`'s "read the decision records and READMEs it cites" has no bound.

*Recommendation.* Mark documents as **lookup** in `CLAUDE.md` and `vtr-worker.md`, with
the tool that queries each: matrices through `compliance.py show`, decisions by the
cited section, `history.md`, `done/` and `reviews/` only when asked (C2, C5). Give the
skill one exemplar per component kind, small and current: `hal/ti` for a sensor
driver, not `hal/virtio` (C4). For learning a library the agent is not changing,
the outline command of [chapter 13](13-follow-up-questions.md) replaces reading its
README and headers through (C13).

### AW-40. Hand-kept indexes and small falsehoods (medium)

Beyond the component tables of AW-1: the review index lacks 20 of 44 reports and its
open counts are stale; the compliance index lacks 11 of 49 matrices; `milestones.md`
lost its "M2 definition" heading, breaking 29 links, has no M5 section, and its M4
definition requires `tools/ci.sh all`, a command retired on 2026-12-12; `README.md`
says phase 9 is next and lists six of the eight areas; `plan/rules.md` cites
`research/protocols/peers.md`, which was never created; `research/README.md` and
`FORMAT.md` describe a record pipeline nothing uses; `CLAUDE.md`'s preset list omits
`linux-fma`. The full list is in the audit's "Broken links and paths" table and its
findings 5, 6, 9, 15 and 16.

*Recommendation.* Fix the verified falsehoods first; it is about an hour (A1, A8).
Check anchors as well as files in the link check (B6). Then generate the review and
compliance indexes (B10).

### AW-41. The "why" is findable by number, coarsely and in one direction (medium)

262 of the 1,147 `.cpp` and `.hpp` files cite a decision number, which is good practice and should
continue. Three gaps: the pointer is coarse (decision 0022 is 24 KB with dozens of
sub-decisions, and "decision 0022" does not say which); records do not say what code
they govern (the template has no such field; 14 paths in records are dead); and 13
records are cited by no source file, among them the stream contract (0053, 0054).

*Recommendation.* Add "Governs: `<paths>`" to the decision template and backfill it by
script from the existing citations. Number the sub-decisions of the long records so
code can cite "0022 item 14" (both C14).

## What this means

The repository has two documentation systems. One is checked and correct. The other is
written by hand at the end of a session, by an agent that has just finished the work and
is recording it, and it grows by accretion: nobody deletes. The research found the
same in a study of 2,303 agent context files: they grow by small additions and
deletions are negligible ([chapter 1](01-research.md), degradation mode 6). The remedy
is not more care. It is to shrink the second system by generating what is an index,
checking what is a claim, and moving narrative to where narrative belongs.
