# Self-review: the two other servers by their projects' idiom, and the sweep of their settings

- Date: 2026-12-29
- Task: `/fortunes` and `/cached-queries` on Tokio; a reader's nine findings on both
  servers; a search for each server's best settings; then seven points before the hour.
- Plan item: phase 12r, "The number of connections of each found"; phase 16, the seven
  tests on the other two servers.
- Branch: `worktree-agent-a882721d3b09eb990`, handed over at d739a5b00. The lead's merge
  notes: none so far. The first quiet sweep had not run when this was written.

## Process

- The sweep was written twice. The first version (rounds through all settings, the best
  mean wins) went into a commit, had seven tests and four mutation entries, and then a
  reader's four sentences took it apart: neighbours cannot be told apart by two runs of 6
  s, an option that is tried last has to beat runs of another time, and nobody looks at
  the latency. A page on "how could this name the wrong setting?" before the first line
  would have found all of them. It decides which server looks fast, so it was the riskiest
  piece of the batch, and I treated it as a script.
- The real servers met the sweep at the very end. The try took 14 minutes and showed at
  once what no test with made-up rates had: on a busy computer it named settings without a
  word. A try of one setting would have shown it hours before, as soon as the databases
  were mine.
- The conformance test on Windows ran whole only after all code was done. Its two
  failures by time then cost about 60 runs of single cases, without a cause.

## Inefficiency

- Waiting for the databases: two workers share one set by agreement, by message. Between
  my note that they were free and the answer that they were free again lay 20 minutes, in
  which I could do text alone.
- `check.py done` was planned three times and run once, which was right: 2 min 21 s.
- Two reports went out while nothing was finished, since a turn that ends without one is
  asked for one. The lead had to read three interim reports that said "still waiting".

## Rework

- **`Server.most` and `cannot()`** went away in the other worker's branch while I called
  them. Cause: I built on the inside of a file that another worker was changing. After the
  merge the sweep starts servers through `Suite.running` and `made_of`, which that worker
  keeps for its own programs too.
- **A plan line the wrong way round.** I wrote from memory that the wrong password took
  less work than the unknown email; the run's output said the opposite. Corrected in the
  next commit. The numbers were right, the sentence about them was not looked up.
- **A commit message with "none of 29 since"** left out a run that had printed no verdict.
  The lead had to ask for a line in the plan. I had counted what passed and not what was
  started.
- **The baseline that failed once.** Entry 33 did not run because its test failed without
  a mutation, and I had cut the output to its last five lines, so nobody knows why.
- **A mutant that lived in no program.** `conformance.py` was changed after the last whole
  run on ASP.NET Core, so that whole run was made again: 5 programs, some minutes.

## The work product

- The sweep's decision (which settings go on, who wins, when it is said that the computer
  was busy) and its measuring stand in one class. The decision is a pure function of rates
  and could be tried against a made-up world with known best settings and noise: how often
  does it name one that is more than 3 % slower? Worth doing after the first quiet runs,
  when the noise is known.
- `tried_last` has one option for each server. TechEmpower's programs bring lists of their
  own, so the settings should come from a table for each program, not from the server's
  name.
- Tokio's writing statements give a connection back that may still owe an answer when the
  client has gone. It was found by reading and is in the plan. The type that does this
  right for reading connections (`InUse`) is 20 lines above.
- The two unexplained failures on Windows: the cases measure time on a shared computer.
  One now has its connection beforehand; the other compares measured work and keeps its
  bound.

## Scripts and tools

- `new/all.sh` (scratch): builds a server and runs the whole conformance over all ways for
  each program, with one line for each way. Used more than ten times. Proposal:
  `conformance.py --all`, which builds what is out of date and prints the table.
- Repeats of one case: written by hand as a shell loop five times. Proposal:
  `conformance.py --only CASE --times 12`, which prints passed, failed and **without a
  verdict** and keeps the output of each that did not pass. It would have kept the two
  outputs that are missing now.
- `mutate.py`: when a baseline fails, its output should be kept in a file whose name the
  message gives, without `--show-output`.
- `commit_checks.py` refused a message file that was older than the last commit. Right,
  but I had put a branch switch behind it with `;`, and the staged work came along to the
  other branch.

## Instructions

- "A report is sent once, when nothing is running" and the harness, which asks for a
  report at the end of every turn, contradict each other for a worker that waits for
  another worker. A form for "waiting" of two lines would do.
- "What will stop somebody else's gate goes to the lead by message": between two workers
  who share a file the message goes to the other worker first; the lead's brief said so
  this time, the worker file does not.

## Recommendations

- agent: a program that chooses or judges for others (a sweep, a comparison) begins with
  its list of ways to choose wrongly, and gets its reader before its tests.
- agent: what will run in a quiet window has run once for real, whatever its numbers, on
  the day it is written.
- agent: a count in a message or a plan is made from the runs that were started: passed,
  failed, no verdict.
- script: `conformance.py --times N`, as above.
- script: `mutate.py` keeps the output of a failed baseline.
- code: the sweep's decision as a function, with a simulation of its errors.
