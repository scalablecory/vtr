# Self-review: rooms over HTTP/1.1

- **Date:** 2027-01-01. **Plan item:** phase 16, decision 0294's step 2, with the repairs of
  two readings.
- **Branch:** `worktree-agent-af94f42031dee2048`, 449e481f5 to 925a86315.
- **Merge:** d814d1343 (round t354), no conflict and no fix by the lead.

## What would have found the ten faults without a reader

The first reading found six, the second four. None was a mistake in the loop itself: each
was a state that my tests could not reach or that they forgave.

| Fault | What would have found it |
|---|---|
| A null stop source when the peer watch's frame is refused | The refusal armed from the request's arrival on. My random test armed it in the handler's first line, so every frame made before that was never refused |
| A status changed after the first write loses bytes, and `flush()` spins | A random handler that changes its status at any step. Mine chose it once, at the start. The spin needs a bound on turns without time passing |
| A refused inner frame closes without an answer | The random test's own clause: "a refusal excuses the run". The ends table already said 503, and no test compared the two |
| `write("", io::write)` sends no head | The table of calls and levels, each level at each call, with an empty text as a value |
| Trailers of nearly a buffer's length fail | A sweep over the length, 1 to the limit, in place of the two lengths 1,500 and 5,000 |
| The 100 clears what is due | The same table as the fourth, with a send of the connection's own under way |
| Asking for a room sends the default head | A random status after the rooms, and a small pool with a held answer. One case had the path and the default status, so it could not show it |
| Native TCP keeps the fronts | The shared suite over the native stack with two buffers, when the promise of two buffers was written. I had promised it for all streams from the simulated one: the same mistake as in the batch before |
| TLS's own write has a frame | The sweep of refusals over a TLS pair. I wrote "no send has a frame" from the simulated stream |
| One `write_timeout` for two buffers | A slow client with a held answer and a full buffer, its time held against text's |

Three rules cover eight of the ten:

1. **A random test forgives only what the ends table forgives.** Each clause names its
   row. "A refusal excuses everything" hid a close without an answer twice.
2. **The refusal and the stop are armed before the thing that is tested is made,** not by
   its first line.
3. **A sentence about "every stream" is written after the sweep over simulated, native and
   TLS,** not before. `rooms_below.hpp` makes that one template argument now.

The stricter test then found faults that no reader saw: two of HTTP/1.0's ends, and the
stall of native TCP beside an unread upload, which is older than this work.

## Process

- The type for a connection's end, with its table as a test, came first and was right: no
  finding touched it. The table of who stands in line for a buffer came only with the
  second reading's repair. It should have been the second commit.
- The random test was written before the first reading, as the last self-review asked. It
  was still too mild, because I wrote its clauses from what the code did.
- Rooms went over TLS and native TCP last. Both gave findings the same hour.

## Inefficiency

- The first `check.py done` failed after 4 min 57 s for a build directory configured
  before my CMake change. Its precheck ran beside the tests. First, it would have said so
  in a second.
- A job over the whole set was stopped and started again, for a header that did not compile
  behind `request_parser.hpp`. The benchmark was the first program with both.

## Rework

- `server_rooms.hpp`'s local `struct refusal` shadowed `http::refusal`. No test included
  both headers; GCC's `-Wshadow` found it in `http_bench`.
- The held answer and the front were one send, then two with one limit, then a plan each.
- Seed 3215 over TLS broke a clause of the test, not the code: the client had seen the end
  before the server noted it. A clause about two sides takes the earlier of their times.
- One merge ran although the commit before it in the same call was refused. Nothing was
  lost. They belong in two calls, as the worker rules say.

## The work product

- `server_rooms_send.hpp` is now one plan and one loop, and reads well. `server_head.hpp`
  still holds `respond_awaited` with the watch, the early start and the rest of a body.
  The enters page's row 3 changes the watch: split it there.
- Text's answers still lose a refused first send. Rooms and text now differ in a promise
  that their guide gives in one table. The plan item is right to ask for one of the two.
- A small streamed answer costs 769 instructions more in a room than as text. Nobody has
  looked for where they go.

## Scripts and tools

- `check.py done` could run precheck's look at stale configures before it starts a test.
- `each_refused` and `refuses_each` are the same sweep in two test files. One belongs in
  `http_fixture.hpp`, with the list of answers that are right as an argument.

## Instructions

- "A random test: what does it forgive? Ask of each clause whether the program's user would
  forgive it too" is in `protocols.md`. I asked it and answered from memory of the design.
  Holding each clause against a row of the table is a stricter question.

## Recommendations

- **rule (`protocols.md`):** each clause by which a random test excuses a run cites the row
  of the ends table that allows it.
- **agent:** a promise about all streams is written after the same case ran over the
  simulated, the native and the TLS one.
- **agent:** a sweep or a random refusal is armed before the object under test is made.
- **script:** `check.py done` looks for stale build directories before anything else.
- **code:** one sweep of refusals in `http_fixture.hpp`.
