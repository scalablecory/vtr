# Agent workability review, 2026-12-13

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
clean-up work gets done: the largest file fell from 5,101 lines to 2,297 in two days.

It is degrading at the edges nobody is assigned, at the speed of the work. Three
things stand out.

1. **Everything a script checks is true; everything kept by hand has fallen behind.**
   Links, versions, registry and matrix test names are 100% correct. Area tables, review
   and compliance indexes, the upkeep list, the architecture draft and about eighty
   sampled comments are not. Research on agents is specific that wrong text costs more
   than missing text.
2. **Rules with a tool hold, and rules in prose do not.** The shell-edit hook held 129
   times of 129. The prose rule against `sed -n` was broken 4,492 times, and the soft
   size limit was outrun twelve times in two days. Half the decision records are
   `proposed` under three conflicting definitions of acceptance.
3. **Parallel workers copy instead of share, and nothing reconciles them.** The second
   file system is a fork of the first, the second USB controller diverges from a
   contract written for the first, and the same test run-loop is typed out 75 times.
   Measured duplication is still low (2.9%), so this is early and cheap to turn.

The remedy is the same in all three: move facts from prose into checks, give every
rule a stated enforcement, and add a standing clean-up pass by a fresh context. The
instructions today say how to add; nothing says how to maintain.

## The owner's questions

| Question | Answer | Chapter |
|---|---|---|
| Is the code well organized? | Yes at the component level; the maps above the components lag (six components missing from their tables, no device index, no build table for the web app), and five kinds of thing live in two places | [3](03-organization.md) |
| Does it have high-value comments that make an agent successful with less context? | Often excellent: the best headers state ownership, lifetime, the failure modes and the RFC clause. Three weaknesses: the contract sits at the top of files agents read in windows, thirteen load-bearing contracts are written nowhere, and about 81 sampled comments are wrong | [4](04-comments.md) |
| Does every type and function have a comment? | No. Of public API in headers, 37% of types with a body and 48% of multi-line functions have one. A blanket rule is not recommended; a narrower, checkable rule is | [2](02-measurements.md), [4](04-comments.md) |
| Are concerns separated clearly? | Between components, yes, and it is enforced. Inside large components and between siblings, no: forks, abstractions shaped by their first implementation, single-class subsystems, and undeclared variant macros | [5](05-separation-of-concerns.md) |
| What anti-patterns need correcting? | Convention drift between sessions, re-typed test scaffolding, process narration in code and READMEs, soft rules, dead code and pre-release shims, silent limits, shared index files as collision points | [6](06-anti-patterns.md) |
| What rules, skills and so on need updating? | Sort every rule into enforced, ratcheted or advice; cut `CLAUDE.md` to a map with path-scoped rules; fix the `new-library` skill's exemplars; four new skills; changes to `vtr-worker`, the review skill, `plan/rules.md`, one tool and memory. Draft text is given | [9](09-rules-and-skills.md) |
| What other questions should be asked? | Fourteen, starting with "is what is written true?" and "which rules are actually followed?" | [11](11-questions-not-asked.md) |
| Are patterns applied consistently? (follow-up) | In shape, yes: what a tool creates or checks is at 98 of 98 components. In idiom, no: error types, config validation, statistics and where a protocol's state machine lives are followed by a third to a half | [13](13-follow-up-questions.md) |
| Signatures in `foo.hpp`, implementation in `detail/`? (follow-up) | Yes, with conditions. 53% of public header text is function bodies, and where bodies are already out of the header agents stay out of them (65 reads of another component's `src/` against 1,090 of its headers). The declaration must carry its contract, the rule applies past a size threshold, non-template code goes to `src/`, and an outline tool gives most of the benefit at once | [13](13-follow-up-questions.md) |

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
| 9 | [09-rules-and-skills.md](09-rules-and-skills.md) | Proposed changes to rules, skills, the worker agent, hooks and memory: R-1 to R-11 |
| 10 | [10-degradation.md](10-degradation.md) | Whether it is degrading, the seven mechanisms, and the controls |
| 11 | [11-questions-not-asked.md](11-questions-not-asked.md) | Fourteen further questions, with answers; what could not be answered |
| 12 | [12-recommendations.md](12-recommendations.md) | The ordered backlog, groups A to E, and the five to do first |
| 13 | [13-follow-up-questions.md](13-follow-up-questions.md) | Two follow-up questions: pattern consistency, measured; and the declarations-in-`foo.hpp`, bodies-in-`detail/` layout: AW-42 |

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

Severity is the cost to a fresh agent. Recommendation numbers are in
[chapter 12](12-recommendations.md).

| Id | Finding | Severity | Recommendation |
|---|---|---|---|
| AW-1 | Index READMEs lag the tree | high | A1, B1 |
| AW-2 | `## Files` in a third of components, unchecked against the directory | medium | B2 |
| AW-3 | Three maps are missing (web-app builds, devices, areas) | high | C12 |
| AW-4 | The same kind of thing lives in two places | medium | B8, D5 |
| AW-5 | Names that collide or mean two things | medium | C12 |
| AW-6 | Where a name comes from is not visible | medium | C12 |
| AW-7 | No reference for the build helpers and test drivers | medium | C12 |
| AW-8 | Compliance matrices followed one way only | medium | C4 |
| AW-9 | The contract is at the top of the file; agents read the middle | high | B9, C3 |
| AW-10 | Thirteen unwritten load-bearing contracts | high | D2 |
| AW-11 | About eighty wrong comments and README lines | high | A2, B5 |
| AW-12 | Comments above the wrong declaration | medium | A3, B13 |
| AW-13 | Comments cite reviews, phases and dates | medium, spreading | B4 |
| AW-14 | Things that change together carry no pointer | medium | D1 |
| AW-15 | Numbers without names, units or sources | medium | C3 |
| AW-16 | Audio libraries documented only in READMEs | high for the area | D11 |
| AW-17 | Second implementations are forks of the first | high | D1, D3, D6, D8, D9 |
| AW-18 | Abstractions shaped by their first implementation | high | A5, D4, C8 |
| AW-19 | Headers that are whole libraries; one class holds a subsystem | high | D3, D7 |
| AW-20 | The protocol state machine lives in three places | high for transfer | C4 |
| AW-21 | Two components do one job | medium | D10 |
| AW-22 | Variant macros as an undeclared configuration language | high in compositions | D8 |
| AW-23 | Internals are public; a `detail` class is the API | medium | D15 |
| AW-24 | Tests coupled across components by include path | medium | B8, D5 |
| AW-25 | Every session invents its conventions | high | C4, D12 |
| AW-26 | Test scaffolding re-typed in every file | high | D5, B12 |
| AW-27 | Process narration in the product | medium, spreading | C4, B4 |
| AW-28 | Soft rules are outrun | high | B3, C1 |
| AW-29 | Pre-release compatibility and dead code | medium | D13 |
| AW-30 | Tests that cannot say what failed; tests named for a review | medium | C4, B4 |
| AW-31 | Silent limits and truncation | medium | D14 |
| AW-32 | Shared index files are where parallel work collides | medium | B1, B10 |
| AW-33 | Tools read by their source; failures without a remedy | low to medium | R-4, C12 |
| AW-34 | Forty decisions `proposed`; three definitions of acceptance | high | A4 |
| AW-35 | The architecture draft is unmarked where overridden | high | A6, C11 |
| AW-36 | Rules in up to five places; nine diverged; no precedence | high | C1, C2, C8 |
| AW-37 | Plan files become history; a tick does not mean done | high | A1, A7, B7 |
| AW-38 | Always-loaded documents regrow after trims | medium | B11, C2 |
| AW-39 | A task is told to read more documents than TCP has source | medium | C2, C5 |
| AW-40 | Hand-kept indexes and small falsehoods | medium | A1, A8, B6, B10 |
| AW-41 | The "why" is findable coarsely and one way | medium | C8 (decision template) |
| AW-42 | Half of the public header text is implementation; 18 of 98 components separate it | high for the largest headers | B14, C13, D7 |

## Scorecard

The 30-question rubric of [chapter 1](01-research.md), applied to this tree. "Yes"
means the practice the question asks for is in place.

| # | Question | Result |
|---|---|---|
| 1 | Root instruction file under 200 lines? | **No.** 337 lines, 24.7 KB; larger than before its last trim |
| 2 | Could lines be derived from code or a linter? | **Partly.** The "Current state" paragraph restates `PLAN.md`; the tier and toolchain text repeats `tools/README.md` and `design/toolchains.md`; roughly a third |
| 3 | Root file points to deeper documents instead of containing them? | **Partly.** It points well and also contains |
| 4 | Subsystem rules in nested or path-scoped files? | **No.** None exist |
| 5 | Do instruction sources contradict each other? | **Yes, they do.** 17 duplicated rules, at least 9 diverged; one memory against the ad-hoc process |
| 6 | Does every path, command and tool named in instructions exist? | **Yes** for `CLAUDE.md`, skills and the worker file (0 dead). 1 in `plan/rules.md`, 1 retired command in `milestones.md` |
| 7 | Is each exception-free rule backed by a check? | **Partly.** Dependencies, shell edits, conflict markers, release fields are; size, `## Files`, comments, indexes and the tool-habit rules are prose |
| 8 | Is the enforced set small enough to maintain? | **Yes.** Two hooks and a handful of scripts |
| 9 | Skills under 500 lines, references one level deep? | **Yes.** 197, 87 and 83 lines; no reference files yet |
| 10 | Any always-loaded content generated wholesale? | **No.** All curated |
| 11 | One documented command each for build, test, lint? | **Yes.** `tools/check.py` |
| 12 | Quiet passing output, failures on one line? | **Yes.** A strength |
| 13 | Inner loop in minutes? | **By design** (5-minute limit); not measured in this review |
| 14 | Do check messages say how to fix? | **Mostly no.** The shell-edit hook does; the checks name the problem |
| 15 | Does CI block regressions on every merge? | **By rule, not by a gate.** The outer tier is run before a feature is called done; nothing refuses a merge |
| 16 | Layering checked by a tool? | **Yes.** `check-deps` |
| 17 | Does a grep for a public name find one definition? | **Mostly.** Exceptions tabulated in AW-5 (a formal 20-symbol sample was not run) |
| 18 | `util`/`helper` files and near-duplicate helpers? | No grab-bag components. Helpers are duplicated in tests: 75 run loops, 23 splitmix copies, 6 DMA fakes |
| 19 | Duplicated-block density and trend? | 2.9% non-test, 2.1% test. No earlier figure, so no trend yet |
| 20 | Size distribution and outliers? | 32 files of 1,000 lines or more (16% of lines), down from 27%; 19 over the soft limits, 12 of them new |
| 21 | Usable from header and README alone? | **Usually**, where a header essay exists. Not in the audio libraries; not where a contract is unwritten (AW-10) |
| 22 | One canonical example per recurring task? | **No.** The skill's three exemplars do not follow its own template |
| 23 | Of sampled README and comment claims, how many false? | 81 found false while reading about a fifth of the tree; 8 of 10 sampled architecture statements superseded. A fixed 20-claim sample was not drawn |
| 24 | Do comments narrate history? | 447 comments cite a review id, 75 a phase, 54 a date. Zero `TODO` |
| 25 | A short architecture map with invariants and absences? | **Partly.** The invariants are in `CLAUDE.md`; the architecture document is 1,074 lines and stale |
| 26 | Plans split active from completed; state found in under five reads? | **Partly.** `plan/done/` exists; 54% of open phase text is ticked items, and the M5 phase file has no open item |
| 27 | A mechanical freshness check for documents? | **Partly.** Release fields and matrix claims are checked. Indexes, anchors and README prose are not |
| 28 | A recurring clean-up pass with recorded results? | **No.** `plan/upkeep.md` is a list, not a schedule, and is itself stale |
| 29 | Is agent cost recorded? | **No.** First figures are in chapter 8 |
| 30 | Has any instruction file been tested with and without? | **No** |

The pattern: the clear passes (6, 8 to 12, 16) are the verification and enforcement
the tree already has; the clear failures (1, 4, 5, 14, 22, 28 to 30) are instruction
structure, canonical examples, clean-up and measurement.

## Method

- **Outside research**: about 36 sources (controlled studies, vendor guidance,
  practitioner reports from large agent-written code bases), by a research sub-agent,
  with trust caveats ([chapter 1](01-research.md)).
- **Measurement**: scripts over all 1,151 source files and the git history
  ([chapter 2](02-measurements.md)).
- **Reading**: seven read-only reviewers, one per area, each reading a sample of
  headers, sources, tests and READMEs in depth and checking comments against code;
  one reviewer auditing all 525 Markdown files by script and the core documents by
  hand.
- **Sessions**: statistics over 150 transcripts and 95,387 tool calls of earlier work
  in this repository ([chapter 8](08-sessions.md)).

## Limits

- **Nothing was built or run.** The machine was shared and under load, and the review
  is read-only. Claims that code is wrong (as opposed to a comment being wrong) are
  unverified and listed as open questions (chapter 12, A5), above all the AArch64
  DMA-barrier disagreement.
- **Coverage is a sample.** Reviewers read roughly a fifth of the tree in depth. Each
  set of notes lists what it read and what it did not. Counts such as "81 wrong
  comments" are what the sample found, not a census.
- **The comment-coverage scan is a heuristic.** A hand check of 50 results found 47
  right; its errors under-count documentation. It covers public headers only.
- **The clone scan finds exact normalized windows.** Forks that were edited after
  copying are found by reading, not by the scan, so 2.9% is a floor.
- **The transcript counts bound cost from above.** A search that confirms something is
  not waste, and 47% of events carry no timestamp.
- **Reviewer findings were spot-checked, not all re-verified.** Three duplication
  counts were re-run for chapter 6 and agreed.
- **The research is young.** Most studies are from 2025 and 2026, on smaller
  repositories and mostly Python; chapter 1 marks what is contested.
- The scratch scripts are not in the repository. Chapter 12 (E1) proposes promoting
  three of them to `tools/`.
