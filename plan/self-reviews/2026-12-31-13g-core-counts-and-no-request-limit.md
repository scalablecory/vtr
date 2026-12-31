# Self-review: what each core did, a key for ports in a row, and no limit on requests

- **Date:** 2026-12-31. **Phase:** 13g (Hyper-V on all cores), decision 0292.
- **Task:** first the drawn key, the machine's counts for each core and what splits the
  causes of the dearer request; then no default limit on the requests of a connection.
- **Branch:** `hv-lanes`; the first batch at `0f032fd38`, the second on top of it.
- **The lead's notes:** the first batch merged in round t333; the limit of 1,000 was asked
  to go before the host run, so that HTTPS counts too.

## Process

The counts were made to explain one run on the host, and their meaning was not looked at
under that run's load. `connections` was the stack's `connections_in_use()`, a name that I
took at its word. It counts what is in TIME-WAIT, for a minute each, and the shop ended a
connection every 1,000 requests: at 100,000 requests a second that is some 6,000 ended
ones beside 128 open. The first step should have been a page with each number, what it is
at the load of the run, and what else falls under its name.

The limit itself stood in `server_config.hpp` all along, and three benchmarks had each
worked round it by hand. I had read none of them, though my key was about ports in a row
and the limit is what takes ports out of their row.

## Inefficiency

- The first `done` took 9 min 45 s and ended on a missing changelog line, which `precheck`
  says in 5 s: a run of it alone, right before `done`, would have saved that.
- The three image tests were not reached by that `done`; run by hand, they gave the find.
- `sleep` in the foreground to wait for a job, twice.

## Rework

- `connections` counts open ones alone now. Cause: a name taken for a definition.
- The test for that rested on the 1,000 until the limit went. It asks for
  `Connection: close` now, which says what it means.
- `http_test.cpp` was at its size, and a new case in it was moved after the commit. The
  size check had been run on the file and said "0 failures"; it does not say how much
  room is left. The await beside `?:` was in the same commit. Both were in the output of
  the format step that I read after the commit, in one call with it.

## The work product

- `web::limits::requests_until_close` is for HTTP/1.1 alone, and has no user in the tree.
  It is there because the lead asked that an operator can say it. If nobody does within a
  milestone it should go.
- `requests_per_connection` in `web::limits` means at once, and
  `max_requests_per_connection` in `http` means one after the other. Two names that near
  for two things are a trap; the one in `http` could be `requests_until_close` too.
- `connections_in_use()` in `netstack` does not say that it counts what has ended and
  waits. The line goes in with the next change to that header, which half the tree
  includes.

## Scripts and tools

- `many_on_one.py` (scratch): N requests on one connection against a program, with the
  server's memory and processor time by tenths. It answers "does anything grow", in ten
  seconds, for each server that has an address. Worth a place beside `tools/perf`.
- `size_check.py FILE...` should print the room that is left where a file is within ten
  lines of its limit.
- `done` could run `precheck` first and stop there: it is the cheapest of its parts, and
  its failure made the run void.

## Instructions

- "A test that failed once is run 12 times" was right to ask for the state it failed in:
  alone it passed 12 of 12, and the rate said nothing. What found the cause was the
  question what else could add one connection, and a program that counted reconnects.
- The hook that refuses inline Python also refuses one that writes to the scratch folder,
  which its own text permits.

## Recommendations

- **Rule (tests):** a count that a run will be judged by is read once at that run's load,
  beside a second way to count the same thing.
- **Rule (code):** a default that three callers set back by hand is reported by the third.
- **Tool:** `done` runs `precheck` before all else.
- **Tool:** `size_check.py` prints the lines left near a limit.
- **Code:** the comment of `connections_in_use()`; one name for one meaning of "requests
  of a connection".
