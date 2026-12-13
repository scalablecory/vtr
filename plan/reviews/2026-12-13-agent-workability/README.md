# Agent workability review, 2026-12-13

Index: ids `AW-` (not counted). Subject: What keeps the code base workable for agents and what is degrading: organization, comments, separation of concerns, anti-patterns, documents, past sessions, rules and skills; its findings are placed in phase 13h by backlog item, not by id.

What makes this code base easy or hard for an agent to work in, what is degrading, and
what to do about it. Requested by the owner as an ad-hoc review
([plan](../../adhoc/agent-workability.md)); the tree reviewed is `730e3108`.

This is a review. It changes no code, tool, rule or skill; every recommendation is a
proposal. It goes deeper than the survey of 2026-12-11
([navigability](../2026-12-11-navigability.md)) and does not repeat it: that one counted
file sizes and tool calls, this one read the code and the documents and checked what
they say.

## Verdict

The code base is in the top tier of what the published guidance describes, in the ways
that are hardest to retrofit: a uniform component shape, dependency rules checked by a
tool, one quiet command for build and test, tests that are the specification, and a
habit of citing the specification clause and the decision behind a line of code. Named
clean-up work gets done: the largest file fell from 5,101 lines to 2,296 in two days.

It is degrading at the edges nobody is assigned, at the speed of the work. Three
things stand out.

1. **Everything a script checks is true; everything kept by hand has fallen behind.**
   Links, versions, registry and matrix test names are 100% correct. Area tables, review
   and compliance indexes, the upkeep list and the architecture draft are not, and
   reviewers reading about a fifth of the tree found 81 comments and README lines that
   contradict the code. Research on agents is specific that wrong text costs more than
   missing text.
2. **Rules with a tool hold, and rules in prose do not.** The shell-edit hook refused
   all 129 attempts. The prose rule against `sed -n` was broken 4,492 times, and the
   soft size limit was outrun twelve times in two days. Half the decision records are
   `proposed`, under two conflicting definitions of acceptance.
3. **Parallel workers copy instead of share, and nothing reconciles them.** The second
   file system is a fork of the first, the second USB controller diverges from a
   contract written for the first, and the same test run-loop is typed out 75 times.
   Measured duplication is still low (2.9%), so this is early and cheap to turn.

The remedy is the same in all three: move facts from prose into checks, give every
rule one home and a stated enforcement, and add a standing clean-up pass by a fresh
context. The instructions today say how to add; nothing says how to maintain.

## The owner's questions

| Question | Answer | Chapter |
|---|---|---|
| Is the code well organized? | Yes at the component level. The maps above the components lag (six components are missing from their tables, and there is no device index and no build table for the web app), and three kinds of thing live in two places | [3](03-organization.md) |
| Does it have high-value comments that make an agent successful with less context? | Often excellent: the best headers state ownership, lifetime, the failure modes and the RFC clause. Three weaknesses: the contract sits at the top of files agents read in windows, thirteen load-bearing contracts are written nowhere, and 81 comments and README lines in the sample are wrong | [4](04-comments.md) |
| Does every type and function have a comment? | No. Of public API in headers, 37% of types with a body and 48% of multi-line functions have one. A blanket rule is not recommended; a narrower, checkable rule is | [2](02-measurements.md), [4](04-comments.md) |
| Are concerns separated clearly? | Between components, yes, and it is enforced. Inside large components and between siblings, no: forks, abstractions shaped by their first implementation, single-class subsystems, and undeclared variant macros | [5](05-separation-of-concerns.md) |
| What anti-patterns need correcting? | Convention drift between sessions, re-typed test scaffolding, process narration in code and READMEs, soft rules, dead code and pre-release shims, silent limits, shared index files as collision points | [6](06-anti-patterns.md) |
| What rules, skills and so on need updating? | Sort every rule into enforced, ratcheted or advice; cut `CLAUDE.md` to a map with ten path-scoped rule files, one home per rule; fix the `new-library` skill's exemplars; five new skills; changes to `vtr-worker`, the review skill, `plan/rules.md`, one tool and memory. Draft text is given | [9](09-rules-and-skills.md) |
| What other questions should be asked? | Fourteen, starting with "is what is written true?" and "which rules are actually followed?" | [11](11-questions-not-asked.md) |

Asked after the first draft:

| Question | Answer | Section |
|---|---|---|
| Are patterns applied consistently? | In shape, yes: what a tool creates or checks is at 98 of 98 components. In idiom, no: error types, config validation, statistics and where a protocol's state machine lives are followed by a fifth to a half | [13.1](13-follow-up-questions.md) |
| Signatures in `foo.hpp`, implementation in `detail/`? | Yes, with conditions. About 53% of public header text is function bodies. Agents using a component read its headers and rarely its `src/` (1,090 reads against 65), which is consistent with the idea. The declaration must carry its contract, the rule applies past a size threshold, non-template code goes to `src/`, and an outline command gives most of the benefit at once | [13.2](13-follow-up-questions.md) |
| Is `/* out */` used for output parameters? | No, nowhere. Outputs are mostly returned by value, and the name `out` usually does the marker's job. Recommended instead: a naming rule and a const check, which a tool can hold | [13.3](13-follow-up-questions.md) |
| Are variables named efficiently? | Mostly. One-letter locals are the house style and three in four live ten lines or fewer; about one in ten outlives thirty lines, mostly in the largest files, and 33 files reuse one letter for three or more types. Recommended: a rule by reach, not by length | [13.4](13-follow-up-questions.md) |

## Chapters

| # | File | What it holds |
|---|---|---|
| 1 | [01-research.md](01-research.md) | Outside evidence on agent-workable code bases: 22 principles, 9 degradation modes, what is contested, a 30-question rubric, sources |
| 2 | [02-measurements.md](02-measurements.md) | Size and growth, comment coverage and content, duplication, tests, method and error |
| 3 | [03-organization.md](03-organization.md) | Organization and findability: AW-1 to AW-8 |
| 4 | [04-comments.md](04-comments.md) | Comments: exemplars, AW-9 to AW-16, and the proposed comment rule |
| 5 | [05-separation-of-concerns.md](05-separation-of-concerns.md) | Separation of concerns: AW-17 to AW-24 |
| 6 | [06-anti-patterns.md](06-anti-patterns.md) | Anti-patterns: AW-25 to AW-33 |
| 7 | [07-documents-and-plan.md](07-documents-and-plan.md) | The documents and plan as a map: AW-34 to AW-41 |
| 8 | [08-sessions.md](08-sessions.md) | What 150 past sessions did: how agents find things, where context goes, which rules hold |
| 9 | [09-rules-and-skills.md](09-rules-and-skills.md) | Proposed changes to rules, skills, the worker agent, hooks and memory: R-1 to R-11, with the code rule as draft text |
| 10 | [10-degradation.md](10-degradation.md) | Whether it is degrading, the seven mechanisms, and the controls |
| 11 | [11-questions-not-asked.md](11-questions-not-asked.md) | Fourteen further questions, with answers; what could not be answered |
| 12 | [12-recommendations.md](12-recommendations.md) | How the recommendations fit together; the ordered backlog, groups A to E; the five to do first |
| 13 | [13-follow-up-questions.md](13-follow-up-questions.md) | Four follow-up questions, measured: pattern consistency, the header layout (AW-42), output parameters (AW-43), variable naming (AW-44) |

How to read it: this page and chapter 12 are the summary. Chapters 3 to 7 and 13 hold
the findings, each with its evidence and a recommendation that names its backlog
items. Chapter 9 holds the text of the proposed rules.

Reviewer notes, as written by the eight read-only reviewers (the chapters cite them
as "notes N, finding M"). They hold the per-file evidence, the tables of wrong
comments, the exemplars and the duplicated-helper lists:

| Notes | Scope |
|---|---|
| [areas/01-core-io.md](areas/01-core-io.md) | `libraries/core`, `libraries/io` |
| [areas/02-net-lower.md](areas/02-net-lower.md) | `tcp`, `netstack`, `inet`, `udp` and the lower network stack |
| [areas/03-net-app.md](areas/03-net-app.md) | `dhcp`, `dns`, `mdns`, `http`, `http2`, `quic`, `ntp` |
| [areas/04-security-storage.md](areas/04-security-storage.md) | `libraries/security`, `libraries/storage` |
| [areas/05-time-media.md](areas/05-time-media.md) | `libraries/time`, `libraries/media` |
| [areas/06-platform-hal.md](areas/06-platform-hal.md) | `libraries/platform`, `hal` |
| [areas/07-composition-build.md](areas/07-composition-build.md) | `examples`, `platforms`, `cmake`, `tools`, top-level `tests` |
| [areas/08-docs-plan.md](areas/08-docs-plan.md) | `CLAUDE.md`, skills, `plan/`, `design/`, `research/`, READMEs |

## Findings

Severity is the cost to a fresh agent. The last column lists the backlog items of
[chapter 12](12-recommendations.md) that carry the finding: A makes text true, B is a
check, C is a rule or instruction change, D is code work.

| Id | Finding | Severity | Backlog items |
|---|---|---|---|
| AW-1 | The index READMEs lag the tree | high | A1, A8, B1, B10 |
| AW-2 | `## Files` exists for a third of the components and is not checked against the directory | medium | B2, D17 |
| AW-3 | Three maps are missing (web-app builds, devices, areas) | high | C2, C12 |
| AW-4 | The same kind of thing lives in two places | medium | B8, C2, D5, D8 |
| AW-5 | Names that collide or mean two things | medium | C4, C12, D12 |
| AW-6 | Where a name comes from is not visible | medium | B5, C12 |
| AW-7 | The build helpers and test drivers have no reference | medium | C2, C12, D13 |
| AW-8 | Compliance matrices can be followed one way only | medium | B5, C2, C6, D21 |
| AW-9 | The contract is at the top of the file, and agents read the middle | high | B9, C3, C13, D7, D11 |
| AW-10 | Thirteen unwritten load-bearing contracts | high | C3, C6, D2 |
| AW-11 | About eighty comments and README lines are wrong | high | A2, B4, B5, C6, D20 |
| AW-12 | Comments sit above the wrong declaration | medium | A3, B13, B16, C3 |
| AW-13 | Comments cite reviews, phases and dates instead of saying the thing | medium | B4, B13, C3 |
| AW-14 | Things that must change together carry no pointer to each other | medium | C3, D1 |
| AW-15 | Numbers without names, units or sources | medium | C3, D16 |
| AW-16 | In the audio libraries the README is the only documentation | high for that area | B9, D11 |
| AW-17 | Second implementations are forks of the first | high | A5, C4, C5, C7, D1, D3, D6, D8, D9, D18 |
| AW-18 | Abstractions were shaped by their first implementation and not revised for the second | high | A5, C6, C8, D4, D6 |
| AW-19 | A few headers are whole libraries, and one class holds a subsystem | high | B3, B14, C2, D3, D7 |
| AW-20 | The protocol state machine lives in three different places | high for transfer of knowledge | C2, C4 |
| AW-21 | Two components do one job, and nothing says which is live | medium | C12, D10 |
| AW-22 | Compile-time variant macros are an undeclared configuration language | high in compositions | C2, C12, D8, D22 |
| AW-23 | Internals are public, and one `detail` class is the API | medium | C2, D15 |
| AW-24 | Tests are coupled across components through include paths | medium | B8, C2, D5 |
| AW-25 | Every session invents its own conventions | high | B18, C4, C8, D12 |
| AW-26 | Test scaffolding is re-typed in every test file | high | B12, C2, C5, D5 |
| AW-27 | Process narration leaks into the product | medium | B4, C4, C5, C8, D20 |
| AW-28 | Soft rules are outrun | high as a process pattern | B2, B3, B13, C1, C7 |
| AW-29 | Pre-release compatibility and dead code | medium | B12, C8, D13 |
| AW-30 | Tests that cannot say what failed, and tests named for their origin | medium | B4, C2, D19 |
| AW-31 | Silent limits and truncation | medium | C3, D14 |
| AW-32 | Shared index files are where parallel work collides | medium | B10, C2 |
| AW-33 | A failing check names the problem and not the remedy | low to medium | B17 |
| AW-34 | Half of the decision records are `proposed`, and the documents define acceptance two ways | high | A4, B10, C5 |
| AW-35 | `design/architecture.md` is a 1,074-line draft that does not say where it is overridden | high | A6, C11 |
| AW-36 | The same rule is written in up to five places, and nine have diverged | high | C1, C2, C8, C15 |
| AW-37 | The plan files are turning into history, and a tick does not mean done | high | A1, A7, B7, C8 |
| AW-38 | Always-loaded and often-read documents regrow after every trim | medium | A8, B11, C2 |
| AW-39 | A typical task is told to read more documentation than the TCP library has source | medium | C2, C4, C5, C13 |
| AW-40 | Hand-kept indexes and small falsehoods | medium | A1, A8, B6, B10 |
| AW-41 | The "why" is findable by number, coarsely and in one direction | medium | C14 |
| AW-42 | Half of the public header text is implementation, and 18 of 98 components separate it | high for the largest headers, medium elsewhere | B8, B14, C2, C13, D3, D7 |
| AW-43 | Output parameters have two spellings, no naming rule and no const check | low | B15, C3 |
| AW-44 | One-letter names are the house style, and about one in ten outlives its usefulness | medium | B15, C3, D3, D7 |

## Scorecard

The 30-question rubric of [chapter 1](01-research.md), applied to this tree. The
result column begins with **Pass**, **Partly** or **Fail** where the question has a
right answer, and gives the figure where it asks for a measurement.

| # | Question | Result |
|---|---|---|
| 1 | Root instruction file under 200 lines? | **Fail.** 337 lines, 24.7 KB; larger than before its last trim |
| 2 | Could lines be derived from code or a linter? | **Partly.** The "Current state" paragraph restates `PLAN.md`; the tier and toolchain text repeats `tools/README.md` and `design/toolchains.md`; roughly a third |
| 3 | Root file points to deeper documents instead of containing them? | **Partly.** It points well and also contains |
| 4 | Subsystem rules in nested or path-scoped files? | **Fail.** None exist |
| 5 | Are instruction sources free of contradictions? | **Fail.** 17 duplicated rules, at least 9 diverged; one memory against the ad-hoc process |
| 6 | Does every path, command and tool named in instructions exist? | **Pass** for `CLAUDE.md`, skills and the worker file (0 dead). 1 dead path in `plan/rules.md`, 1 retired command in `milestones.md` |
| 7 | Is each exception-free rule backed by a check? | **Partly.** Dependencies, shell edits, conflict markers and release fields are; size, `## Files`, comments, indexes and the tool-habit rules are prose |
| 8 | Is the enforced set small enough to maintain? | **Pass.** Two hooks and a handful of scripts |
| 9 | Skills under 500 lines, references one level deep? | **Pass.** 197, 87 and 83 lines; no reference files yet |
| 10 | Is always-loaded content curated, not generated wholesale? | **Pass.** All hand-written |
| 11 | One documented command each for build, test, lint? | **Pass.** `tools/check.py` |
| 12 | Quiet passing output, failures on one line? | **Pass.** A strength |
| 13 | Inner loop in minutes? | **Pass by design** (5-minute limit); not measured in this review |
| 14 | Do check messages say how to fix? | **Fail**, mostly. The shell-edit hook does; the checks name the problem |
| 15 | Does CI block regressions on every merge? | **Partly.** By rule: the outer tier is run before a feature is called done. Nothing refuses a merge |
| 16 | Layering checked by a tool? | **Pass.** `check-deps` |
| 17 | Does a grep for a public name find one definition? | **Partly.** Exceptions are tabulated in AW-5; a formal 20-symbol sample was not run |
| 18 | `util`/`helper` files and near-duplicate helpers? | No grab-bag components. Helpers are duplicated in tests: 75 run loops, 23 splitmix copies, 6 DMA fakes |
| 19 | Duplicated-block density and trend? | 2.9% of non-test code, 2.1% of tests. No earlier figure, so no trend yet |
| 20 | Size distribution and outliers? | 32 files of 1,000 lines or more (16% of lines), down from 27%; 19 files or functions over the soft limits, 12 of them new |
| 21 | Usable from header and README alone? | **Partly.** Usually, where a header essay exists. Not in the audio libraries, and not where a contract is unwritten (AW-10) |
| 22 | One canonical example per recurring task? | **Fail.** The skill's three exemplars do not follow its own template |
| 23 | Of sampled README and comment claims, how many false? | 81 found false while reading about a fifth of the tree; 8 of 10 sampled architecture statements superseded. A fixed 20-claim sample was not drawn |
| 24 | Do comments narrate history? | 447 comments cite a review id, 75 a phase, 54 a date. Zero `TODO` |
| 25 | A short architecture map with invariants and absences? | **Partly.** The invariants are in `CLAUDE.md`; the architecture document is 1,074 lines and stale |
| 26 | Plans split active from completed; state found in under five reads? | **Partly.** `plan/done/` exists; 54% of open phase text is ticked items, and the M5 phase file has no open item |
| 27 | A mechanical freshness check for documents? | **Partly.** Release fields and matrix claims are checked. Indexes, anchors and README prose are not |
| 28 | A recurring clean-up pass with recorded results? | **Fail.** `plan/upkeep.md` is a list, not a schedule, and is itself stale |
| 29 | Is agent cost recorded? | **Fail.** First figures are in chapter 8 |
| 30 | Has any instruction file been tested with and without? | **Fail** |

The pattern: the passes (6, 8 to 13, 16) are the verification and enforcement the tree
already has; the failures (1, 4, 5, 14, 22, 28 to 30) are instruction structure,
canonical examples, clean-up and measurement.

## Method

- **Outside research**: about 36 sources (controlled studies, vendor guidance,
  practitioner reports from large agent-written code bases), by a research sub-agent,
  with trust caveats ([chapter 1](01-research.md)).
- **Measurement**: scripts over all 1,151 source files and the git history
  ([chapter 2](02-measurements.md)); for chapter 13, further scans of the public
  headers of the 98 components under `libraries/` and `hal/` (share of lines in
  function bodies, pattern counts, a survey of short names).
- **Reading**: seven read-only reviewers, one per area, each reading a sample of
  headers, sources, tests and READMEs in depth and checking comments against code;
  one reviewer auditing all 525 Markdown files by script and the core documents by
  hand.
- **Sessions**: statistics over 150 transcripts and 95,387 tool calls of earlier work
  in this repository ([chapter 8](08-sessions.md)), and for chapter 13 the reads made
  in the 94 sessions that edited a component.
- **Proofreading**: a fresh reader checked the finished report for numbers that
  disagree, findings without a placed recommendation, wrong cross-references and
  recommendations that contradict each other; its findings were applied. A script
  was then run to confirm that every finding has a backlog item, that every item
  cited in a chapter exists, and that every link and anchor in the report resolves.

## Limits

- **Nothing was built or run.** The machine was shared and under load, and the review
  is read-only. Claims that code is wrong (as opposed to a comment being wrong) are
  unverified and listed as open questions (chapter 12, A5), above all the AArch64
  DMA-barrier disagreement.
- **Coverage is a sample.** Reviewers read roughly a fifth of the tree in depth. Each
  set of notes lists what it read and what it did not. Counts such as "81 wrong
  comments" are what the sample found, not a census.
- **The comment-coverage scan is a heuristic.** A hand check of 50 of its results
  found 47 right; its errors under-count documentation. The headline figures are for
  public headers.
- **Chapter 13's scans are heuristics too.** The share of header lines in function
  bodies comes from a brace-depth scan that was not hand-checked line by line; the
  pattern and name counts are regular expressions; a read counts as "another
  component's" only if the session edited nothing there, which under-counts.
- **The clone scan finds exact normalized windows.** Forks that were edited after
  copying are found by reading, not by the scan, so 2.9% is a floor.
- **The transcript counts bound cost from above.** A search that confirms something is
  not waste, and 47% of events carry no timestamp.
- **Causes are inferred.** That parallel workers produce the forks and the convention
  drift fits the evidence, but there is no single-worker history to compare with.
- **Reviewer findings were spot-checked, not all re-verified.** Three duplication
  counts and the cited line counts were re-run and agreed or were corrected.
- **The research is young.** Most studies are from 2025 and 2026, on smaller
  repositories and mostly Python; chapter 1 marks what is contested.
- The scratch scripts are not in the repository. Chapter 12 (E1) proposes promoting
  three of them to `tools/`.
