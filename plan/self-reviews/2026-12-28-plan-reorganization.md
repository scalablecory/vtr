# Self-review: the plan arranged around M6

- **Date:** 2026-12-28. **The ask:** `plan/briefs/benchmarking-round.md`, "Plan Reorg".
- **Branch:** `worktree-agent-ac102b5771963da7b`: a proposal (afd83195c), hand-over 1
  (merged as e6a49fa44), hand-over 2 (7056ac4c6, merged as 87655d8f2).
- **The lead's notes:** no conflicts but `PLAN.md`'s generated part, no fixes. After the
  merge `merge.py check` and `check.py done` passed (160 s, `block`'s 13 tests).
  `plan.py start "Fair first"`, tried as a new session would, was enough to begin.

## The lead's question: what it cost, and what it brought

**The cost,** from this session's transcript: 176 minutes from first to last line, 71 of them
one wait for the review of the proposal. 326,000 tokens written, 1.8 million put into the
cache, 40 million read from it; 1,426 tool calls, 761 of them Edits. No library was built.
The lead's and the reviewer's time are not in this.

**What it brought,** in bytes, 6e7679770 against 87655d8f2:

| | Before | After |
|---|---|---|
| Phase files | 1,354,677 | 976,662 |
| `PLAN.md` and the files directly in `plan/`, with `plan/tools/` | 616,211 | 305,236 |
| `plan/briefs/` | 178,454 | 54,637 |
| `plan/adhoc/` | 527,272 | 605,212 |
| `plan/done/` | 884,225 | 1,698,026 |

- What a session may have to read went from 2.15 MB to 1.34. **The plan as a whole did not get
  smaller:** the text moved. Work that is open is still a megabyte.
- The gain is in what is read first. The page for one item is 2 KB (`plan.py start`), and
  `PLAN.md`, claims and rules together are 45 KB. That this saves tokens is likely and not
  measured: `tools/sessions/stats.py` counts the text that a session reads, so compare ten
  sessions from before 2026-12-28 with ten after it.
- 22 of 2,386 open items left. The plan holds as much work as before; it is only easier to
  find.

## What would keep it from growing to 2 MB again, besides the size check

The check stops one file from growing. It does not stop fifty files, and it can be satisfied by
moving text into design notes, as I did. The causes that I saw while I moved it:

1. **Evidence was written into the tick.** "Done" came with 10 to 60 lines of measurements,
   although the commit, the CHANGELOG and `tests/README.md` have them. Cure: a ticked line has
   one sentence and a commit. `plan.py check` could refuse a ticked item over 3 lines of its
   own; today it measures open items only.
2. **Every finding became an open item,** and nothing ever asks whether anybody still wants
   it. 2,364 items are more than this project will do. Cure: a finding below a stated worth
   goes into the component's "Known hazards", not into the plan; and at each milestone the
   lead reads the open items of the next one and closes what nobody would miss.
3. **Notes to another session were appended and never taken away** (126 KB for the Linux
   lead, 46 KB of claims). Cure: whoever merges the work closes its claim in that merge;
   `merge.py check` could name the claims that cite the merged branch.
4. **A move left its history behind** ("moved from 13k on 2026-12-14, word for word"). Git has
   it. Cure: `plan.py move` keeps its one line, and nobody writes a second.
5. **One total.** `plan.py check` could print the bytes of all open plan files and fail when
   they pass a number, 1.4 MB today, lowered as the ratchet is. Without it I expect the design
   notes to be the next 400 KB file.

The first and the fifth are small and worth doing now. The second is the real one, and no tool
does it.

## Process

- The order was right: a proposal first, then tools with tests, then renames, then text. The
  reviewer turned the order of the boards and the hidden waits round before a line had moved.
- I should have written `settle` and `detail` before the proposal's numbers: I sorted 1,727
  items by first lines with a script of my own, `census` then counted 2,328, and the
  difference needed a paragraph of explanation.
- The shape check should have come before the new phase files of hand-over 1. They were written
  by hand to a shape that the check then defined, and some were touched twice.

## Inefficiency

- About 30 introductions were changed one Edit at a time. That is judgement and cannot be a
  script, but turning `## X` into `### X` under `## Items` can, and it was some 40 of the
  Edits.
- I printed whole phase files to find their first 20 lines, twice after summaries of my
  context.

## Rework

- **594ac0a3d was committed while `census`, in the same command, said "6 lost".** I had not
  made the commit depend on it. The cause was harmless (main had gained six items in 12r), but
  I did not know that when I committed. Afterwards the commit hung on `census` by `&&`.
- A call that the shell-edit hook refused had a neighbor in the same batch which ran, with line
  numbers that were no longer true. I stopped it before it wrote. Dependent steps do not
  belong in one batch.
- In phase 16 I added a sentence to an item's first paragraph, and `census` called the item
  lost. It knows an item by that paragraph, so a reworded item always looks lost.

## The work product

- `census` proves that an item exists, not that its text is whole. "Shorter by N" is a hint
  that nobody has to answer. I read those lines and compared none of them byte for byte.
- "Reached when" speaks of "every item below" in 19 phase files, and in several (13d, 13f,
  13i) of little else. It satisfies the check and says nothing that a reader did not know.
  For those three somebody who knows the subject should write what a user has then.
- I ticked 12c's "Hazards recorded" as closed by the lead, on the strength of the accepted
  proposal, where it was half a line. That moved four review ids; the report said so, but a
  question before it would have been cleaner.
- I took the use after free in `http`'s `pipelined_client` over from the notes without
  reproducing it. It is first in phase 23, and may be old.

## Instructions

- "`tools/check.py done` ends each hand-over" and "no library builds" met: `done` chose
  `block`'s tests for one changed comment. I left it out and said so; the lead ran it in 160
  s. `done` could treat a header whose change is in comments alone as text.
- The worker file is 60 KB, nearly all of it about code. For a task of documents alone some
  tenth of it applied, and it came back into the context after each summary.

## Recommendations

- **script:** `plan.py check` refuses a new ticked item over 3 lines of its own, and holds the
  open plan files together to a total that only falls.
- **script:** `merge.py check` names the claims that cite the merged branch.
- **script:** `check.py done` starts no build for a change in comments alone.
- **skill (`merge-worker`):** a claim is closed in the merge that ends it; at a milestone the
  lead closes the next one's items that nobody would miss.
- **rule (`.claude/rules/plan.md`):** a commit of moves hangs on `census` by `&&`; an item's
  first paragraph is not reworded in the same commit as a move.
- **agent:** a short worker file for tasks of documents alone.
- **plan:** a real "Reached when" for 13d, 13f and 13i.
- **measure:** the text that ten sessions read before and after 2026-12-28.
