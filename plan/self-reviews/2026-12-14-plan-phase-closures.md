# Self-review: the phase-closure proposal (2026-12-14)

- Task: a proposal for the owner on which phases close under the new closing rule, and
  where each leftover item goes (text only).
- Plan item: none; the lead's request after `plan/rules.md`'s "Closing a phase" paragraph.
- Branch: `worktree-agent-a9896b455a9248f26`, proposal commit 52967b81, main merged in
  9bfa6ca3.
- Merge: 935fcb1f. Lead's notes: no conflicts, no fixes; docs_check, indexes and
  decisions all clean after the merge.

## Process

The order that worked: grep the checkbox counts for all 22 phase files first. That
showed which phases had any tick worth looking at: 10, 11, 12, 12d, 13, 13f, 13h, 13j.
The zero-tick phases were "stays open" without reading them. Then I read 10, 11, 12, 13
and the 13b stub in full, and only the heads or top-level items of 12d, 13j and 13f.

Done differently: I would grep the destination phases' section headings (13k's
"Measurements that need no board", 15's "The owner's items", 13g's "Clouds") before
reading phase 10 in full. I chose destinations while reading, then searched for sections
to fit them, and changed three of them midway (the benchmark numbers went from "phase 11
Carried over" to 13k).

## Inefficiency

- Reading phase 10 whole (433 lines, most of it ticked M4 evidence) cost the most
  context. Only the 20 open lines and their parents mattered. A listing of each open
  line with its parent's first line would have been enough.
- I spent four or five calls checking claims one at a time:
  - whether the crypto skeleton had landed (headers, then the README benchmarks section,
    then `git log -S`);
  - whether the hazards are in READMEs;
  - whether GAP-8 is cited anywhere else.
- I wrote the 13b section before grepping `decisions-and-risks.md` for the NIC decision.
  That led to one edit after the docs check.

## Rework

- I corrected one sentence: "goes to decisions-and-risks.md if not already listed" became
  "already listed". The cause was writing a conditional instead of running a 1-second
  grep first.
- No lead fixes.

## The work product

- Line numbers anchor every item. They go stale as soon as the other worker's
  `tools/plan.py`, or any edit, touches a phase file. The quoted first lines are the
  durable key, and the lead should apply the moves by quote, not by line.
- Some leftovers are sub-items whose meaning depends on their parent (for example "the
  AArch64, Cortex-M33 and RV32 builds checked..."). I proposed a one-line parent bullet
  for these. A rule for how a moved sub-item keeps its context would settle it for every
  closure.
- Gathering every benchmark-numbers leftover in 13k is my judgment. An item per library in
  one section might suit `tools/plan.py`'s generated list less well than leaving each in
  its library's phase. The owner's answer decides it.
- I did not verify every claim in the "Status rows" table: the 13f review state is marked
  "not checked".

## Scripts and tools

- **`tools/plan.py open FILE`**
  - Output: each unticked checkbox line with its line number, first line, parent item's
    first line and any review ids it cites.
  - Saves: reading a 400-line phase file to find 20 open lines. I did this by grep plus
    reading the whole file. The other worker's `tools/plan.py` may already cover it, so
    the lead should check before filing.
- **`tools/plan.py counts`**
  - Output: ticked and open per phase file, top-level and total.
  - Replaces: the shell loop I wrote with `grep -c`.
  - Feeds: the status-row check, which could then flag a row that says "Not started"
    above a file with ticks (12d, 13h, 13j, 12f, 13g today).
- **`tools/indexes.py`:** it worked as documented. `write reviews` then `check reviews`
  is two commands where one would do, but that is minor.

## Instructions

- The brief said "Watch for items that are review-finding fixes (... open review
  findings go to the next phase's plan)". "The next phase" is ambiguous where the order
  is not numeric: PLAN.md's ordering puts 13h and 13j ahead of 11 and 12b. I chose the
  phase whose subject fits (12b for TLS hardening, 12c for network findings) and said so
  per row. A line in `plan/rules.md` would remove the guess. It would say "the next phase"
  means the phase whose subject continues the work, or the next by number when none does.
- `plan/rules.md`'s closing paragraph says leftovers move "word for word". It does not
  say what happens to a group heading that is open only because of its moved sub-items.
  I proposed ticking such headings in place. The rule could say so.
- The agent file's report shape for text-only items worked; no friction.

## Recommendations

- script: a `tools/plan.py open FILE` mode (open lines with parent and ids) and a
  `counts` mode that flags a "Not started" status row above ticked items.
- rule (`plan/rules.md`, "Closing a phase"): a group heading open only for moved
  sub-items is ticked at the move; a moved sub-item goes under a one-line bullet naming
  its parent.
- rule (`plan/rules.md`): define "the next phase" for carried review findings when the
  order is not numeric.
- prompt (closure briefs): ask for destinations by section heading of the receiving
  phase, and tell the worker to list those headings first.
