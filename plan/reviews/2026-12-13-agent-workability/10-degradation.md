# 10. Degradation: what erodes, how fast, and what holds it

The owner's premise is that code bases lose workability over time. This chapter asks
whether that is happening here, by what mechanisms, and what would stop it. The
repository is eight days old, so "over time" is short, but the growth is fast enough
(283,000 source lines, 1,000 commits) that the trends are already measurable.

## 10.1 Is it degrading?

Mixed, and the split is instructive.

**Improving since the survey of 2026-12-11:**

| Measure | 12-11 | 12-13 |
|---|---|---|
| Largest file | 5,101 lines | 2,296 |
| Files of 2,000 lines or more | 4 | 2 |
| Share of lines in files of 1,000 or more | 27% | 16% |
| Search noise from fuzz corpora | 53 of 96 hits | removed (`.ignore`) |
| `check.py list` in a fresh worktree | 180 s | 7 s |
| READMEs with `## Files` | 0 | 38 |

Every one of these was a task somebody was given. Named, bounded clean-up work gets
done here, and done well.

**Degrading in the same two days:**

| Measure | Evidence |
|---|---|
| New over-limit files and functions | 12, after the size rule landed; 2 exception entries grew ([chapter 2](02-measurements.md), 2.1) |
| `CLAUDE.md` and `PLAN.md` | both larger than before their trim |
| Indexes | 6 components, 20 review reports and 11 matrices missing from their tables |
| Decisions | all 40 records since 0041 are `proposed` |
| The clean-up list itself | lists as open six splits that merged |
| Review ids in code | 447 comments and 23 test names; no earlier count, but each review round's fix commits add them |
| Forks | `exfat`/`fat`, `lan95xx`/`ecm`, the netstack IPv6 path, each already diverging |
| Markdown | doubled in one day (2026-12-12) |

So: what was assigned improved, and what nobody was assigned eroded at the speed of
the work. That is the finding. The research reports the same from larger
agent-written code bases: quality prompting improves the starting point and does not
change the slope, and the teams that hold the line do it with scheduled clean-up and
mechanical checks, not with instructions
([chapter 1](01-research.md), degradation mode 1 and P21).

## 10.2 The mechanisms

Seven mechanisms account for nearly every finding in chapters 3 to 7. They are
properties of how the work is done, so they will keep producing findings until the
process changes.

1. **Append-only writing.** A session ends by recording what it did: a tick with its
   evidence, a status row, a CHANGELOG entry, a README Verification paragraph, a line
   in `CLAUDE.md`. Nothing in the process deletes. Documents therefore grow in
   proportion to work done, and the current state is buried in the history of how it
   was reached. (AW-27, AW-37, AW-38.)
2. **Hand-kept copies.** An index, a README's API list, a prose statement of a rule
   that also exists as JSON. Each copy is right on the day it is written and wrong
   after the next change elsewhere. The audit found no exception: wherever a checked
   form and a prose form both exist, the prose is the one that drifted. (AW-1, AW-11,
   AW-36, AW-40.)
3. **Parallel workers who cannot see each other.** Several agents in separate
   worktrees (129 sub-agent sessions in eight days), each briefed with its own task. Each needs a DMA fake, a run loop, an
   RNG, a register style, a README shape, and writes one. Each second implementation
   is built from the first by copy. (AW-17, AW-25, AW-26.)
4. **The first implementation defines the abstraction, and nobody owns its revision.**
   The worker that adds xHCI is scoped to `hal/xhci`; the contract in `usb/host.hpp`
   belongs to an item that is ticked. (AW-18.)
5. **Rules that warn.** A rule with no consequence is followed when it is convenient,
   and the first inconvenient case is exactly the one the rule was written for. (AW-28;
   chapter 8, 8.3.)
6. **Process vocabulary leaking into the product.** The review system produces ids, and
   the fix commit writes them into the code, where they outlive their meaning. (AW-13.)
7. **Completion claims that outrun the evidence.** A tick with "partial" under it; a
   decision "proposed" that everything depends on; an upkeep item open after its work
   merged. Each is a small gap between what the record says and what is true, and an
   agent has only the record. (AW-34, AW-37.)

None of these is a failure of care by any one session. Each session did what its
instructions said. The instructions describe how to add, and nothing describes how to
maintain.

## 10.3 What holds

The repository already contains the answer in miniature. Compare two rules introduced
at about the same time:

- "Don't edit files through the shell" got a hook. It was tested 129 times and held
  every time.
- "Read with Read, not `sed -n`" got a sentence. It was broken 4,492 times.

And two kinds of document:

- Component versions, matrix test names, registry entries and Markdown links are
  checked by scripts. All are 100% correct.
- Area tables, review indexes and upkeep lists are kept by hand. All are stale.

The controls that follow from this, in order of leverage:

### 1. Move facts from the hand-kept set to the checked set

Every index that lists files should be generated (the component rows of the area and
backend tables, the decisions index, the review index and its open counts, the
compliance index; B10). Every claim that can be checked should be (README identifiers
resolve; `## Files` matches the directory; a component has a row; a ticked item
carries no `partial:`). Each such move removes a class of drift permanently. Group B
of [chapter 12](12-recommendations.md) lists them; nearly all are text scans.

### 2. Ratchets, not warnings

For anything with an existing backlog (file size, headers that are mostly bodies,
review ids in comments, cross-component test includes, public types without a
comment, long-lived one-letter names): record today's violations, fail on a new one,
and never let an entry grow. The backlog then shrinks at whatever pace upkeep
allows and cannot grow in the meantime.

### 3. A standing clean-up pass by a fresh context

The practitioner reports converge on this, and one team measured the alternative: a
fifth of each week spent on manual clean-up, which did not scale, until background
agents took it over. A fresh session matters because the session that wrote the code
does not see its own duplication.

A proposed `upkeep` skill (C7), run after each batch of merged worker branches and
before each milestone, by an agent that did none of the work (E3):

1. Run the scans: clones across components, same-named structs in three or more test
   directories, the size ratchet, the comment-id ratchet, the index checks, the
   README-claim check, the dead-symbol report.
2. Regenerate the generated indexes.
3. Fix, as pure moves in commits of their own: extract a helper copied three times;
   split a file over its limit along its banners; tick upkeep items that are done;
   delete dead code; move a phase's ticked body to `plan/done/`.
4. Report: what the scans found, what was fixed, what needs the owner (a decision, a
   rename of published names).
5. Record the scan counts (ratchet sizes, clone share, findings) as a trend. The
   four session numbers of chapter 8 are taken at each milestone instead (E2), since
   they need comparable sessions.

Its budget should be explicit. A reasonable starting point is one upkeep pass per
five to ten worker merges, sized to fit the outer tier's twenty minutes of checking.

### 4. Make the lead's merge the point where siblings meet

Workers cannot see each other; the lead sees all of them. Two additions to the merge
procedure (the `merge-worker` skill of chapter 9, with the report fields of R-9; C5,
C7): read each worker's "what I copied or
adapted" list and either place "mirrored in" comments or queue the extraction; and
when two branches added the same kind of thing (a fake, a helper, a config
convention), reconcile them before the second merge, while both authors' reports are
at hand.

### 5. Deletion as part of "done"

Add to `plan/rules.md` "What implemented means" (C8): the work removed what it made
obsolete. Concretely: the README lines, comments and index rows that described the old
behaviour; the helper it replaced; the phase text that is now history. The research
counted deletions in agent context files and found almost none; a rule that names
deletion as part of the job is the only counterweight available.

### 6. Budgets for the always-read documents

A byte limit on `CLAUDE.md`, `PLAN.md` and each skill, checked (B11). Adding over the
limit means removing something. Without a budget, the trim of 2026-12-11 lasted two days.

### 7. Measure workability directly

Every control above is a proxy. The direct measure is what a session costs: tool calls
before the first edit, searches per session, text read per session, tool error rate
(chapter 8, 8.6). Record them at each milestone (E2). If they rise while the code base
grows, workability is falling whatever the proxies say; if a restructure of the rules
is worth doing, they should fall.

## 10.4 What cannot be known yet

- Whether the current structure holds at three times the size. The uniform component
  shape scales by design; the single-class subsystems (`stack`, `xhci`, `mdns`) and the
  shared index files do not.
- Whether agent-written architecture stays coherent over months. The team with the
  most experience says it does not yet know ([chapter 1](01-research.md), 4.7).
- How much of the cost in chapter 8 is avoidable. The counts bound it from above.
