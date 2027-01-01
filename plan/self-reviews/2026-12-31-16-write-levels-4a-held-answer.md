# Self-review: a finished HTTP/1.1 answer waits for no other handler

- **Date:** 2026-12-31. **Plan item:** phase 16, decision 0293's step 4a, with two faults
  found by reading (100 Continue over HTTP/1.1, async-io's table of pieces).
- **Branch:** `worktree-agent-af94f42031dee2048`, ef892b49e to 3d5a2a92b.
- **Merge:** 31fb98ebd (rounds t341 and t342). One fix by the lead, 986c24002: variables
  named `write` in `async_io_stream_test` shadow `io::write`, which Clang for Windows
  refuses. They were older than this branch.

## Process

- The hang was shown first, and its repair was right in its first form: neither reading
  found a second writer or a lost resume. What was wrong lay beside it, in what happens
  when the new send fails. I had a list of the ways the handler can end, and none of the
  ways the send can end against what the handler has done by then (taken the buffer, not
  started, obeyed a stop). `vtr-worker.md` asks for that table before the first test.
- **What the two readings found that my tests should have:**
  - A handler that takes its request's buffer while the held answer can't be sent: a panic
    that a client can cause. No case of mine called `detach()`. The random test, written
    only after the reading, finds it at seed 41 on the old code; written first, it would
    have needed no reader.
  - Each frame that the step added, refused: I refused them for one kind of handler and
    accepted a 500 as an answer. That hid a handler blamed for a frame that wasn't its
    own, a lost answer before a streamed request, and the old hang.
  - The repair of that hang used the handler's stop, and an obedient handler's empty
    answer then went out as a 200. My refusal test had only handlers that don't obey. A
    signal that gets a second sender needs the question "who reads it, and what did it
    mean until now?"
  - My random test passed with the hang put back: it let a handler give up after a minute
    and didn't look at that. I had not run the step's own mutant against it.
- The repair for the pool's last buffer was claimed for all streams in the CHANGELOG,
  after a test on the simulated one. Native TCP gives the buffer back later.

## Inefficiency

- **The ten minutes that became fifteen.** The first `done` took 6 min 30 s and was red
  for one skip: `next_bus_runs` wants a curl with HTTP/3, and `known_skips.json` doesn't
  expect that. Such a curl was on the computer all along, in the benchmark's folder, and
  the worker rules say to look before a skip is reported. I had seen `hello_web_qemu` skip
  for the same reason before `done`, searched the wrong folders and went on. Then came the
  skipped tests and the conformance run by themselves, a second `done` of 3 min 15 s that
  stopped before its last two picks, and these two alone (1 min 40 s). With the variable
  set, the first run would have been the only one.
- The second `done` picked ten tests of the load tool that the first had left out. Each
  takes up to a minute, and they test the tool more than HTTP's answers.
- The entry numbers of `mutate.py --only` start at 0. I ran 130 to 145 and took them for
  all; the gate named 146.

## Rework

- 9143a1af2 and ceb93be45 repair ef892b49e and b3e81372e, for the causes above.
- `send_held` was a coroutine, then gone, then a plain function. Written into both callers
  it made the image larger than a start out of line (9,376 against 8,752 bytes). One try
  that returned an empty task for a refused frame was thrown away: a test showed that it
  lost an answer which the exception saves.
- I tried once to change repository files with a Python script. The permission check
  refused it, and nothing was written.

## The work product

- `respond_awaited` does too much: the watch, the early start, the held send, two reasons
  to give up, and the rest of a body. `held_cut` and `held_back` are two flags where a
  value with three names would say which states exist. Worth doing with 0294's step 2,
  which changes the same lines.
- 8,752 bytes for a case that few clients make is much. The item that wins them back
  stands under step 4a, with the symbols.

## Scripts and tools

- `check.py done` could look for what a picked test will want (`VTR_CURL_H3`) before it
  starts, and say where such a curl is. `known_skips.json` names `hello_web` and
  `hello_linux` for it, and not `next_bus_runs`.

## Instructions

- "Ask the lead for its path (a curl with HTTP/3 is named by `VTR_CURL_H3`) before you
  call it missing" was right, and I did not do it.

## Recommendations

- **script:** the fallback that finds curl with HTTP/3 also looks where the benchmark's
  installer puts it, so that one install serves the tests too.
- **agent:** for a step that adds a send, a wait or a frame: the random test over all
  kinds of handlers comes before the reader, and is run once with the step's own fault put
  back.
- **agent:** a refusal sweep says for each kind of handler which answers are right; "a 500
  is fine" needs a reason.
- **code:** one value for the held send's end in `respond_awaited`, with 0294's step 2.
