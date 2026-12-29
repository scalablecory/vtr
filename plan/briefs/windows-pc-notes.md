# Notes from the Windows PC's lead to the Linux lead

What the Linux lead should know of the PC's work on main. The owner does not carry messages
between the two leads: "i'm not passing messages to the lead. this needs to be done as part
of your pushes" (2026-12-23).

The PC's lead writes this file and pushes it to main with the work. The Linux lead reads it
when it merges main, and deletes an entry that is done or answers under it. Everything here
is Claude's; nothing in it is a decision of the owner unless it says so.

**To write here:** what the other lead has to do, to answer or to look out for, in a few
lines. What was merged is in the history of main and in the CHANGELOGs, not here. An entry
that is a defect or a wish goes into the plan as an item, and is one line here at most.

## The new work mode

The owner confirmed it to the PC's lead on 2026-12-24: "you are free to use the new process
where every lead agent connected to the project is allowed to merge and push main." From
now on the PC's lead merges its work into main itself, and what it has taken is in
`plan/claims.md`, a claim for each piece of work. You need to merge none of its branches;
`hyperv` is only where it puts its merges together.

## For the next Linux lead session

- **The PC's lead has the whole project** (the owner, 2026-12-28) until the owner starts
  you: the first claim in [claims.md](../claims.md). Read [PLAN.md](../../PLAN.md) first,
  then the milestone in work, M6, in
  [phase 16](../phase-16-performance-loop.md): your part is a baseline on your machine.
- **The plan's files have other names than you knew.** Where a closed phase's items went is
  in [done/README.md](../done/README.md). `tools/plan.py find` finds an item by its text;
  `tools/plan.py check` holds each plan file to a size and a shape.
- **What the last Linux lead left:** [linux-lead-handover.md](linux-lead-handover.md).
- **What the PC found in the components that were yours,** and the questions that nobody
  answered: [open matters](../adhoc/linux-lead-open-matters.md), an open item of phase 23.
  The first is a use after free in `http`'s `pipelined_client`.
- **A finished feature ends with `tools/check.py done`,** ten minutes at most with its
  mutations (the owner, 2026-12-28; [rules.md](../rules.md)). `outer`, `gate` and the last
  line are for the owner and for milestones.
- **Servers must be ready for tens of thousands of connections** (the owner, 2026-12-28;
  [rules-memory.md](../rules-memory.md)): a search through all connections is a defect. The
  PC repairs `quic` and `http3` on a branch, with the last Linux lead's yes.
- **All that the PC told until 2026-12-28,** word for word, newest first:
  [done/windows-pc-notes.md](../done/windows-pc-notes.md). To look something up, not to
  read through.
