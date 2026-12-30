# Self-review: the faults of the benchmark on Windows that nobody had explained

- **Date:** 2026-12-30. **Task:** phase 12r, four faults of the servers on Windows: the
  standstill of 190 ms, a call beside the password hashes, a wrong password's cost on
  ASP.NET Core, and a client that leaves Tokio's server while it writes. Branch
  `worktree-agent-a721293374e8da89d`.
- **Merged:** ef14fa6fa as 77b18eb66.
- **The lead's notes:** no conflicts and no repairs; the suite's tests passed after it.
  The lines for `suite.py` and `connections.py` went to who has these files.

## Process

- **The cause of the standstill was one control away for an hour.** At 07:32 a program of
  mine that asks no network, bound to one processor at our low priority, missed 8 % of its
  time, 381 ms at a stretch. The same program at normal priority would have taken one more
  minute. I wrote "at the same low priority" beside its number and changed the processor,
  not the priority. The lead asked for that test at 08:42, and 90 runs then showed it.
- **What I did in that hour:** a program that watches the threads' states, one that
  watches the databases' threads, one that looks who took the processor, and some 230 runs
  of 4 s. They showed that threads stood ready without a processor, which was needed. They
  could not say why, and I closed the item with "Windows does it", which was no more than
  half of the answer: we had set the priority ourselves.
- **The rule from it:** when a program gets no processor, list first what our own starter
  does to it (priority, mask, job object), and change each of these alone, before anything
  watches the system.

## Inefficiency

- `queries` failed twice with "beside.exe does not answer": the program of TechEmpower's
  rows was not built for Windows. Its build then hit my limit of 400 s and had to go on
  later. Building both programs at the start would have cost nothing.
- The first round of the priority test ended after 23 runs, since others' closed
  connections had used up the ports that I allow. The script stopped where it should have
  waited; it waits now.

## Rework

- **The ports.** At about 08:06 a trial of 150 rounds with 100 new connections each left
  15,276 of Windows' 16,384 ports in TIME_WAIT, on the computer of somebody who works
  there. I had counted before the start, when there were few, and not worked out that the
  script itself needs 15,000. The count now stands in each script's loop, and a script says
  how many connections it makes before it makes them. My brief had the rule; what it did
  not say is that one count before the start says nothing about the run.
- **Tokio's writes.** My repair let a write go on after its client had left, and took the
  connection to PostgreSQL inside the new task. So writes nobody waited for stood in line
  before clients who were there. The reader found it. `place_order`, in the same file, took
  its connection first. The cell "all connections are lent" against "the client leaves" was
  not in my list.

## The work product

- `beside.at_normal_priority` is a variable of a module, set by who measures. A parameter
  of `Server` and `run` would be plainer, but both are called through files that others
  were changing. Worth doing when `on_windows.py` is next open.
- Nothing on the page tells a run that was hit. At normal priority there was none over
  100 ms in 59 runs, all of Tokio's server; the other two were not tried so.

## Scripts and tools

- The programs that watch the threads (`witness.cpp`) and set a priority (`prio.cpp`) are
  scratch and were not kept. A `tools/` program that says for a process on Windows how long
  its threads stood ready without a processor would answer the open line "the load tool
  says there which run was hit". What it costs on the tool's own processor is not known.

## Instructions

- "wait above 3,000" (`vtr-worker.md`, on TIME_WAIT) reads as one count before the start.
- The rule of low priority on Windows has no word on measuring: that a longest answer
  taken at low priority says something about us and not about the server.

## Recommendations

- **agent:** the TIME_WAIT rule says: work out the connections that a script will make,
  and count inside its loop.
- **agent:** low priority is for development; what judges a longest answer or a P99 runs
  at normal priority, or says that it did not.
- **skill (`measure`):** a table of what our own starter sets, each changed alone, comes
  before any watching of the system.
