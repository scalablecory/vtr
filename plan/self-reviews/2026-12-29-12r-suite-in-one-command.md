# Self-review: the benchmark suite in one command

**Header.** 2026-12-29, phase 12r, the suite's programs (`suite.py`, `suite_check.py`,
`connections.py`, `suite_long.py`, `suite_all.py`). Branch of the suite's worker, merged
as 49fa3eb2e. The lead's notes: one conflict, in PLAN.md's generated part, and no fix.

## Process

- The command that goes from start to page should have been the first program, with steps
  that did little, and not the last. Each part worked alone for hours before anybody ran
  them one after the other, and the first such run found a fault in five minutes.
- I began to measure before every row worked. The owner stopped it ("You need to be
  testing that it works fully, not partially, before you start getting numbers"). A trial
  of every row came only after that, and it found faults that belonged before any number.
- A server that is compared was given time-outs of our own before anybody had read what
  its client does with them.

## Inefficiency

- The two finished parts of the one-command run took 4 min 56 s and 3 min 11 s, and the
  trial before the fault was not made again, since each step keeps a note that it passed.
  That note paid for itself on its first day.
- Measurements beside other workers' builds (6.4 processors of clang at the last one) said
  nothing. The price of the extra timer on `/me` could not be seen in two pairs of runs.
- Two edits of the plan and the detail file were for a sentence that the judge's answer
  changed an hour later. The text could have waited for the verdict.

## Rework

- **`suite_check.py --rows me` could never end with 0.** It counted the rows that nobody
  had asked for as failed. All its tests looked at cells or at the table, none at the exit
  status for a part. It was so since `--rows` came.
- **A limit that is known failed the trial and the check** (vtr by HTTP/3 with 2,000
  connections), so the one command could not have passed. Only the thought of running all
  steps in a row showed it.
- **ASP.NET Core's memcached client.** Five time-outs in two seconds make it leave the
  server alone for ten; our time-out of a second brought that about on a full server. The
  first repair changed the time to connect alone, and one of two runs still failed. The
  second was right, and the judge added that the two times must differ.
- **`--program aspnet=PATH`** would have started the shop for TechEmpower's rows. It was
  found by reading, when the copy of two programs was written down for a person.
- An Edit whose text ended in a space lost it once more (`LIBRARIES ='debs`). The rule was
  known; the lint found it.

## The work product

- `suite_check.py` and `suite.py --try` answer nearly the same question. The first is
  quicker and has five ways, the second goes the whole path. One program with two depths
  would be less to explain; not worth it before the baseline is taken.
- `suite.py` is the module that all others import and holds servers, processors, starts
  and the page's facts. The table of servers could be a file of its own, as
  `suite_rows.py` is.
- What a server cannot do yet is said in `suite.py` by hand, and main's image learned
  HTTP/3 while `take_machine` still denied it. The program should be asked, not a table.
- The command has not run on a second computer, nor its two measuring steps at full
  length.

## Scripts and tools

- `build/why_enyim.py`, a script of mine, made one start with one row, kept the server's
  log and counted given lines in it. I ran it at least six times. As
  `suite.py --only-start SERVER ROW --keep-log` it would serve the next such question.
- `mutate.py --only` takes indices that start at 0, while an editor shows lines. I gave a
  wrong index once; `--match` with the entry's `why` is the better habit.
- `check.py done` left out the ASP.NET Core sources, "which no known test reads". The
  conformance run by hand is their only test, and nothing reminds a worker of it.

## Instructions

- "What takes over ten minutes is asked of me first" worked well: the lead's answer was
  three rows, about 8 minutes in place of 45, and it found a fault that a trial of all
  rows would not have met.
- The brief grew to 62 messages. Later ones replaced earlier ones, and after each summary
  most of the reading was of what no longer held. A message that ends others should name
  them.

## Recommendations

- **rule:** a tool of several programs has the command that runs all of them first, with a
  shortest setting, and it runs after each part that is added.
- **rule:** a program that takes a part of its work (`--rows`, `--only`) has a test of its
  exit status when the part passes and the rest was never tried.
- **rule:** before a time-out of a library is changed, read what the library does after
  several of them run out.
- **script:** `check.py done` names the conformance command when a server's sources under
  `benchmarks/suite/servers/` changed.
- **code:** ask a server which ways it speaks, in place of the list in `suite.py`.
- **agent:** a lead's message that overtakes others says which.
