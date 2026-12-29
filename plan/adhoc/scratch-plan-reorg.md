# The plan around M6: what was decided (scratch; removed when the move is made)

The ask: `plan/briefs/benchmarking-round.md`. The owner on its first draft, 2026-12-28: "the
real board will need to wait; I need to make sure you don't block the project on M7 not being
complete. real hardware should be moved to a later milestone." The rest is Claude's reading,
decided by the lead that day after a fresh reviewer's verdict. Counts: 6e7679770, by a script.

## 1. Milestones

| New | Was | Goal, and what is in it | What the owner has then |
|---|---|---|---|
| **M6 The first performance loop** | M6 | Measure vtr beside Tokio and ASP.NET Core, find where the cycles go, make those places fast. The lowest concepts settle on the way. 12r (suite), 16 (loop) | One command for the comparison; pictures of where the time goes; a report of what became faster and what did not |
| **M7 Raspberry Pi 3B, emulated** | part of M8 | hello-web and the 3B's parts on QEMU and register models. 25 | An image for a Pi 3B with nothing left to write; what only a board can show is listed |
| **M8 KVM and Hyper-V** | M9 | Images as good as a Linux server on the same machine: every core, disks, a console, long runs. 13g | An image to start on either, its numbers beside Linux and Windows |
| M9 The framework | M5b | One source for a service on every host. 12i from batch 2, 18 (hello-web's edges), 22 (Windows) | A service of one's own, from a guide |
| M10 Foundations | M8, M18 | One style of errors, the heap, shared drivers, the store: 13j, 13i, 13f, 12e; then a second loop over 12k, 12j, 17 | A tree in one style; the speed that M6 left |
| M11 Guides, APIs, website | M5c | Each library easy to begin with: 12l, 12m, 19, 20, 21, 23, 24, 12o, 12q | Every library with a guide and an API fit to ship |
| M12 Encrypted DNS | M7 | hello-web's names asked in secret. 11d | The same, seen on its dashboard |
| M13 All other software | M18, parts of M8, M17, M19 | What needs no board: 13d (audio), 11e, 12b, 12c, 12d, 12f, 12p, 13, 13c, 13e, 13h, 26 (other boards, emulated), 28 (clouds, on QEMU) | The other libraries and drivers |
| M14 Real boards | M10 to M17 | The Pi 3B first: 15d; then 15, 15b, 15c, 15e to 15h, 27 (the HAT's bench) | Each board running |
| M15 Clouds | M19 | 14 | Images on AWS and Azure |

**No "reached when" has an act of the owner,** a board, an account or a machine that is not
there; before M14 none is needed. Such things stand in each phase file's "owner's part", and
`PLAN.md` collects them in one list with what each unlocks. An unanswered one leaves a row
"not measured" and holds up nothing.

**M6 is reached when** the suite runs each row for an hour without a crash, with memory and
disk level; each computer that takes part has a baseline and traces; the owner has the
pictures and both reports; and the notes are a skill that a fresh session has used. Costs that
no trace asked for stay in 12k, 12j and 17.

**What M6 asks of the owner** (the lead asks): the way for the Hyper-V machine to the database
(a port, a firewall rule); its runner's limit of 8 processors; when the suite may have the
whole PC; the installs on the Linux computer; starting the Linux lead.

**Missing in 12r;** each becomes an item there: H2C; the sustained run (fresh database, bounded
logs and traces, a stop before the disk is short); a row for KVM; TechEmpower's scenarios on
all three servers; the Linux computer's set-up. H3C: no standard has it (RFC 9001), so no row
compares it; the traces show encryption's share instead.

**The Linux lead is woken when,** on this PC, every row has run, Hyper-V on every core among
them (one that waits for the owner alone says "not measured"); the sustained run has passed
for each server; and the repairs that change numbers are on main: many connections, HTTP/3's
rate, large answers. One page then says what to install, the one command, its time, and where
results go.

**Long runs** say their threads and their time. Until the owner gives this PC for a run, all
stay within 4 threads and are marked so; no timer starts one without the owner's yes.

**A finished feature keeps the speed,** from M6's end on, by three checks:
1. *In `check.py done`, inside the ten minutes.* If the change reaches the shop's server, its
   simulated twin answers each call over HTTP/1.1, 2 and 3 and counts instructions,
   allocations and copied bytes a request. More than 2 % over the number in the tree: repair
   it, or raise the number in that commit with its reason, which the lead reads. Aim: 90
   seconds, not measured; else it asks fewer calls.
2. *Once a day that main moved, started by a lead, nobody waiting.* The old and the new program
   by turns: it sees what counting can't (caches, locks, an image's exits). A loss beyond the
   spread is repaired before the next feature of whoever made it.
3. *At each milestone,* the whole suite, beside the last one's page.

**The owner's earlier orders that give way,** each marked with its date where it stands:
- 2026-12-17: Hyper-V after all Pi drivers; the Pi 3B's software with the other boards'; one
  milestone for each board, x86-64 first.
- 2026-12-23: the framework right after M5; guides and APIs before M6 (the lead's placing);
  12j and 12k whole in M6. 2026-12-19: security diagnostics in M6; now 18, in M9.
- Kept: the heap, exceptions and 12e before any hardware (2026-12-13); a board's phase writes
  no drivers (2026-12-13); in M6 tables that grow (2026-12-21) and TechEmpower (2026-12-25).

## 2. Phases

Close: 11c, 12h, 12n, 13k, each into the files below. An old number is never used again. New:
16 to 28. The names, and what goes where, will be in plan/done/README.md after hand-over 1.
`plan.py census` compares with a commit and fails on an open item that is neither in the plan
nor among the drops with reasons. Doubles, 5: "QPACK images" twice (12h); three lines on
GitHub's workflows are one (13f, 13h); TechEmpower's database client (in 12r); 12c's "Hazards
recorded" asks for no work.

## 3. One shape, checked by `plan.py check`

A phase file has these parts alone, in this order, at most 40 KB: goal and "reached when" (12
lines); now (8); what holds for every item (60); items, an open one with at most 25 lines of
its own; the owner's part; notes. Detail over the 25 goes whole into a design note under
`plan/adhoc/`, linked. Hot files, KB at most: `PLAN.md`, `plan/milestones.md` 12;
`plan/rules.md` 26; `plan/claims.md`, `plan/tools.md` (an index) and the notes for the Linux
lead 10; `plan/upkeep.md` 30. Where a limit fights with sense, sense wins and the file is
named. `plan.py start "FIRST LINE"` prints the one page an agent needs.

## 4. Phase 16

Fair first; baseline; traces; buckets and report 1; the five concepts, a page each before
code; optimizing and report 2; notes that become a skill. Its text is in its file.

## 5. The move

Hand-over 1: tools, new files, items, links, milestones. Hand-over 2: closed text, hot files,
shape. 12r last, when the lead says so. Never touched: `CLAUDE.md`'s invariants and process.
