# Self-review: a load without an answer, and connections that were refused once

- **Date:** 2026-12-30. **Task:** phase 12r, messages 84 and 85: a load in which nothing
  was answered is a failed start and no rate of 0, and why ASP.NET Core refused
  connections by HTTP/3 with 2,000 of them on one processor.
- **Merged:** e7183dfde as 7ed871d0a, without repairs. 8417cbbc6 was being merged when
  this was written, so what came after it is not known here.

## Process

- **The fault was ours, and the question that found it was what our tool does, not what
  the server does.** The page said that ASP.NET Core refused 500 connections and lost 23
  requests. MsQuic's source explains the refusal, but not the lost requests. The tool
  tried each connection once before the load, began without the refused ones, and let them
  knock on a server that was busy with that load.
- **I did not ask it by myself.** My report of message 84 called both failures "other
  reasons" and warned that the row may stay "not measured" for ASP.NET Core. The lead's
  second question in message 85 was how our tool opens 2,000 connections. The code that
  answers it is one `while (tried_ != links_.size())`, a minute's reading that belonged
  before that report. A failure that a page puts on a server is first held against what
  the tool did in that second.
- **The first repair treated the sign.** A rate of 0 came from the same opening under
  load, perhaps in part; it was not looked at again after the second repair. The rule is
  right on its own, since a page must not end in a traceback.
- **What was right:** one real start before the closing checks. The script tests of
  message 84 were green, and the real server showed the refusals and a sentence on the
  page that was no longer true ("its loads lasted a second").

## Inefficiency

- Both real tries of message 85 ran into my own limit of 200 s, because the search for a
  rate took 2 min 10 s where it had taken 1 min. Nothing was lost, since the same command
  goes on, but the limit should have come from the last run's times with room.
- Six WebFetch questions for sources gave parts of an answer. `curl` of the five files and
  a grep gave all of it at once.

## Rework

- **I named a cause for `databases_test` before I had counted.** I took it for a chance
  meeting of two programs; the repeats said 6 of 12. `ss -s` then showed 21,543
  connections in TIME_WAIT, left by the suite's own check beside it. Main's plan had the
  same guess from another worker, with 257 good runs: theirs ran when no such check did.
  "Repeat it as it failed, with what ran beside it" is the rule, and the state of the
  ports is part of that.
- A docstring that I had shortened became a line of 184 characters, and the commit was
  refused while the next command of the same line ran on. The try then ran on files that
  were not committed.
- My stub first set its start anew with each caller (`value_or(emplace(now))`). Reading it
  once more found that before the build.

## The work product

- **The limit of 30 s for the opening has no test.** It needs a stub that takes one
  connection every two seconds. It is worth a case when somebody is in that file.
- `not_all_open()` and `nothing_answered()` are asked one after the other in `suite.py`
  and `suite_check.py`, and `suite_trace.py` asks only the second. One function, "why this
  load is no measurement", would leave no place that forgets one. That fits the split of
  `suite.py`.
- vtr and Tokio were not run with the new opening. What is said of them is from source.

## Scripts and tools

- `check.py done` could say how many ports are in TIME_WAIT when a test fails on a port,
  as it says the load. It would have named the cause in the first failure, for the worker
  before me too.

## Instructions

- "A failure is reported with the step and the settings in which it came" was kept, and it
  did not help: the report was exact and still blamed the wrong side.

## Recommendations

- **Rule** (`.claude/rules/tests.md` or the `measure` skill): when a page or a report puts
  a fault on another program, it says what ours did in that moment, read from the code.
- **Script:** `check.py` prints the sockets in TIME_WAIT beside a test that failed on a
  port.
- **Code:** one function for "why this load is no measurement", with the split of
  `suite.py`; a case for the 30 s.
