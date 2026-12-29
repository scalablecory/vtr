# Proposal: the plan around M6 (scratch; removed when the move is made)

The ask: `plan/briefs/benchmarking-round.md`. All below is Claude's reading, counted at
6e7679770 by a script; files that do not exist yet are plain text.
**In short:** M6 is the owner's five steps, M7 the Pi 3B, M8 KVM and Hyper-V; all else keeps
the order that the owner gave it, behind them. Of 1,727 open items (sub-items counted) M6
has 100 and what is found missing below (306 before), 5 go as doubles, none is lost.

## 1. Milestones

| New | Was | Goal, and what is in it | What the owner has then |
|---|---|---|---|
| **M6 The first performance loop** | M6 | Measure vtr beside Tokio and ASP.NET Core, find where the cycles go and make those places fast. The lowest concepts settle on the way. 12r (suite), 16 (loop) | One command for the comparison, on both computers; pictures of where the time goes; a report of what became faster and what did not |
| **M7 Raspberry Pi 3B** | M13, part of M8 | hello-web and the board's parts on a real Pi 3B. All of it on QEMU and models first, then on the board. 15d | A card for a Pi that then serves hello-web; each part "tested", or named as not |
| **M8 KVM and Hyper-V** | M9 | Images as good as a Linux server on the same machine. Every core, disks, a console, long runs. 13g | An image to start on either, its numbers beside Linux and Windows |
| M9 The framework | M5b | One source for a service on every host. 12i from batch 2, 18 (hello-web's edges), 22 (Windows) | A service of one's own, from a guide |
| M10 Guides, APIs, website | M5c | Each library easy to begin with. 12l, 12m, 19, 20, 21, 23, 24, 12o, 12q | Every library with a guide and an API fit to ship |
| M11 Encrypted DNS | M7 | hello-web's names asked in secret. 11d | The same, seen on its dashboard |
| M12 Foundations | M8 | One style of errors, the heap, shared drivers: 13j, 13i, 13f. Then a second loop over 12k, 12j, 17 | A tree in one style; the speed that M6 left |
| M13 to M19 One board each | M10 to M12, M14 to M17 | 15 x86-64, 15b RP2350, 15c ESP32, 15e Zero 2 W, 15f Pi 4B, 15g Pi 5, 13e GPSDO HAT | Each board running |
| M20 The rest; M21 Clouds | M18; M19 | 13d (audio), 11e, 12b to 12f, 12p, 13, 13c, 13h, 15h; then 14 | The other libraries; images on AWS and Azure |

**M6 is reached when** the suite runs each row for an hour without a crash, with memory and
disk level; both computers have a baseline and traces; the owner has the pictures and the
report; and the notes are a skill that a fresh session has used. It does not wait for every
known cost: those stay in 12k, 12j and 17 until a trace asks for one.

**Missing in 12r against the owner's list;** each becomes an item there:
- H2C: 12r says "by TLS alone". H3C: no standard has HTTP/3 without encryption (RFC 9001).
  First, who can do it (MsQuic perhaps, not checked)? What can't be done the page says.
- The sustained run (fresh database, bounded logs and traces, a stop before the disk is
  short); a row for KVM, which M6 names; TechEmpower's scenarios on all three servers.
- **The Linux computer's set-up.** The owner's yes to PostgreSQL, memcached, Rust and MsQuic
  was for this PC. It is asked for the Linux computer before its lead is woken.

**The Linux lead is woken when** all rows have run on this PC, Hyper-V on every core among
them, and one page says what to install, the one command, its time, and where results go.

**A finished feature keeps the speed,** from M6's end on, by three checks:
1. *In `check.py done`, inside the ten minutes.* If the change reaches the shop's server,
   its simulated twin answers each call over HTTP/1.1, 2 and 3 and counts instructions,
   allocations and copied bytes for each request, which needs no quiet machine. More than
   2 % over the number in the tree: repair it, or raise the number in that commit with its
   reason, which the lead reads. Aim: 90 seconds, not measured; else it asks fewer calls.
2. *Once a day that main moved, nobody waiting.* The old and the new program by turns, on
   each computer: it sees what counting can't (caches, locks, an image's exits). A loss
   beyond the spread is repaired before the next feature of whoever made it.
3. *At each milestone,* the whole suite on both computers, beside the last one's page.

**The owner's earlier orders that give way,** each marked with its date where it stands:
- 2026-12-17: the Pi 3B after DNS, all Pi drivers and three boards; Hyper-V after the drivers.
- 2026-12-23: the framework right after M5; guides and APIs before M6 (the lead's placing).
  So M6 measures today's APIs, and 12i builds on what M6 settles. 12j and 12k whole in M6.
- 2026-12-19: security diagnostics in M6; now 18, in M9.
- 2026-12-13: the heap, exceptions and 12e before any hardware; now after the Pi 3B. A
  board's phase wrote no drivers; now one file, "on QEMU and models" before "on the board".
- Kept in M6: tables that grow (0124, 2026-12-21) and TechEmpower (2026-12-25).

## 2. Phases

**Close:** 11c, 12h, 12n, 13k. An old number is never used again: "13k" in a comment still
finds its file, in `plan/done/`. **New:** 16 to 24.

| Old | Open | Goes to |
|---|---|---|
| 12h | 214 | 17 memory and code size 82, 18 hello-web's edges 55, 12k 46, 16 14, 12r 9, 12c 5, 15d 3 |
| 12m | 448 | 19 web 100, 21 buses, chips, boards 71, 20 storage, time, media 70, 12m core and I/O 69, 23 network 53, 24 operating systems 29, 15d 28, 13g 20, 16 8 |
| 13f; 13k | 107; 36 | 15d 54, 13f 27, 15g 21, 15b 2, 13e 1, 13h 1, 15e 1; 15d 21, 15f 5, 15g 5, 15b 3, 13f 1, 15c 1 |
| 13g; 13j; 14 | 68; 73; 20 | 22 Windows 40, 13g 19, 16 9; 13j 66, 16 7; 14 17, 13g 3 |
| 12i; 12n; 11c | 31; 5; 1 | 12i 29, 12k 2; 21 5; 12c 1 |
| 28 others | 724 | stay; their closed text goes (12l: 191 ticked items) |

`plan.py census`, new, compares with a commit and fails on an open item that is neither in the
plan nor in a list of drops with reasons. Doubles, 5: "QPACK images" twice (12h); three lines
on GitHub's workflows are one (13f, 13h); TechEmpower's database client (in 12r); 12c's
"Hazards recorded" asks for no work and goes to READMEs. Later ones are listed the same way.

## 3. One shape, checked by `plan.py check`

A phase file has these parts alone, in this order, and at most 40 KB: (1) goal and "reached
when", 12 lines; (2) now: what is in work, by whom, what is next, 8 lines; (3) what holds for
every item, 60 lines (12l's rubric stays there, so 172 links to it hold); (4) items in order
of work, an open one with at most 25 lines of its own; (5) the owner's part; (6) a loop's
notes. By today's words 15d and 19 (52) and 17 (41) are over: trimmed, or split.

Hot files, KB now and at most: `PLAN.md` 43, 12 (what is now, what waits for the owner,
milestones, a line a phase); `plan/milestones.md` 34, 12; `plan/rules.md` 33, 26 (words that
later ones replaced move, none is deleted); `plan/claims.md` 46, 10; `plan/tools.md` 337, 10,
as an index to a file for each bucket of its 413 open requests, 40 each; `plan/upkeep.md` 68,
30; the notes for the Linux lead 127, 10. The rest goes to `plan/done/`. **One page to start:**
`plan.py start "FIRST LINE"`, new: the milestone's goal, parts 1 to 3, the item, its claim.

## 4. Phase 16, the performance loop

- **0. Fair first** (20 items): many connections (in work), tables that grow, large answers
  and HTTP/3's rate (13g; mended, to be measured), `tls-stream` out of memory (TSM-1).
- **1. Baseline** and **2. traces** on both computers, uncapped and at 50 %: VTune, uProf, and
  an image's own samples ("later" in 12r, needed here).
- **3. Buckets.** A list in the tree gives each function its area: system and hypervisor,
  driver, TCP or QUIC, TLS, HTTP, routing and handler, JSON, database clients, buffers and
  copies, allocation, scheduling, idle; at most 5 % without one. *Report 1,* a page: cycles a
  request by area for each protocol and system, flame graphs, each copy of a request's bytes
  on its way, and the most that each area could win.
- **4. The concepts** (14 items: streams, handlers as types): buffers, I/O, streams, the HTTP
  server's API, data in place or copied. A page each before code: the program as its author
  writes it, the one extra step for the most speed, its cost on Linux, Windows, KVM and
  Hyper-V. hello-web's and the shop's source are the test, read by somebody new.
- **5. Optimize,** the largest bucket first, each with numbers before and after on all
  systems, until three in a row win under 3 %. *Report 2:* won, tried in vain, left.
- **Notes** as it goes, three lines each: what was done, its cost, what is quicker. They end
  as a skill with its tools, tried by a new session on one bucket.

## 5. The move

Held now: 12r and benchmarks/suite; `quic`, `http3`, `netstack`, `web-host`; `net-linux`,
`net-windows`, `web-server`. There only links change, by tool. Main is merged before each.
*Hand-over 1:* the tools (census, start, close, which moves a file and mends every link to it);
then the items by `plan.py move`, with `PLAN.md`, `CLAUDE.md`, rules and skills. *Hand-over 2:*
closed text, hot files, shape; last 12r alone and the Linux lead's page. `PLAN.md` then says
what needs only the owner: the website online, Contour's listening, a Pi 3B, the Linux yes.
