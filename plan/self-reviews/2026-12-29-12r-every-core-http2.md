# Self-review: HTTP/2 and h2c in `web::serve`, on every core

- **Date:** 2026-12-29. **Task:** phase 12r, batches 7 and 8 (decision 0289 items 23 to
  26): `web::h2`, and what `http2` lacked for it.
- **Branch:** `worktree-agent-aac6c2eeabfa8764f`, handed over at 02f02ded0. This was
  written while the lead's merge round ran, so the merge commit is not named here.
- **The lead's notes so far:** no conflict. The round has linux-clang, linux-asan,
  windows-clang and `hello_web_qemu` with a curl that speaks HTTP/3.

## Process

`http2` got its parts first (two signals, an object for each request, a limit on
streams, pages for refusals), each in a commit of its own, then `web::h2`. That held. Two
things in the order did not.

**The reader came when `web::h2` stood on several cores, and most of what it found was in
`http2`.** From 5feded3da (12:34) to e444e880c (14:01) the branch did little else than
repair. The two worst faults were older than the batch and in `hello_web` too: a
connection that got no memory for a frame left while its handlers still ran on what it
held, and a streamed response whose end got no frame ended the program.
`web_server_memory_test` already refused each block in turn, over HTTP/1.1. The same sweep
over HTTP/2 (`web_server_h2_memory_test` now) finds such faults. It should have been the
first test of `web::h2`, before h2c and before several cores.

**The first repair broke two honest clients.** It counted the handlers of reset streams
to the limit, and gave a head a deadline. A client that cancels and asks again at once
was then refused, and one that took a large answer slowly was ended for a head that had
long arrived. I had written tests for the client that misbehaves and none for the browser
that does the same thing for a good reason. `vtr-worker.md` asks for the ordinary senders
first, for "a promise about what comes over a wire"; I did not read a refusal that is
added in a repair as such a promise. It is one.

## Inefficiency

- **The probes, the footprint and the showcase's sizes were left for last,** and a quiet
  window came before them (14:06 to about 14:30). They could have run after a0ac9c988 at
  13:47, and once more for what e444e880c changed.
- **I ran `http2`'s set twice** (29 s each), because the first run went through `tail
  -15` and showed 15 of its 36 lines. `vtr-worker.md` forbids it in one sentence.
- **"Greenhouse on windows-clang" stood in my list of open points until the end,** when
  I saw that the example is registered for Linux alone. `check.py list --tests` with a
  preset would have said so when I wrote the point down.

## Rework

- **The size in the changelog was written twice, and was out of date in between.** +1,418
  bytes after the first repairs, +3,201 at the end, and the sentence named `head_late`,
  which was gone. A sentence with symbols and bytes belongs in the last commit that
  changes code, not in the first.
- **The wait for a handler's end was built three times:** none, then 100 ms that each
  freed slot renewed, then once for each handler. The table of a slot's states (free,
  open, reset with its handler still working, answered with its handler still working)
  against what the client may do (ask, cancel, cancel and ask) has the second and third
  in its cells. I drew it after the reader's second answer.
- **Two mutants of the reader lived** in the repaired code though all of mine were
  killed. Mine changed the lines that I had thought about; its own changed a condition
  that I had taken for granted (`r.status || !last`).
- **A commit took another commit's message.** A hook refused a call that wrote the
  message file and committed; I gave the commit alone again, and the file of the same
  name was an old one. `--amend` mended it.

## The work product

- The room that a reset stream keeps costs 903 bytes in each image with HTTP/2, on
  x86-64 (`wait_room` and `hold_for_room`). Every image pays, also one whose handlers
  never outlive their stream. A handler type that promises to be done at once could leave
  it out with an `if constexpr`. Worth a look when `http2`'s storage changes, not now.
- `server_connection` has now three times (`head_timeout`, `request_timeout`,
  `window_timeout`), an idle time and the wait for room, each judged at its own place in
  the loop. One function that answers "what is the next deadline, and what does it end"
  would be easier to test than five.
- Not measured: HTTP/2's speed on several cores, and many quiet connections. At some 110
  KiB each, 10,000 of them are a gigabyte, so it is not ready for the owner's tens of
  thousands of connections before the storage on demand is in.

## Scripts and tools

- `probe.py`'s help says that the include folders of every library are there. With
  `--like TARGET` only the target's are, and `--link web-json` does not add its own; I
  gave them by `--flags="-I..."` in the third call. Without `--like` it might have worked
  at once; I did not try. The help or the tool should change.
- `done` says "5 skipped" without their names. I took them from `build/logs/`. One line
  with the names and the reasons, as `check.py test` prints them, would do.
- The machine has a curl that speaks HTTP/3 and the tests skip for want of it, since
  nobody sets `VTR_CURL_H3`. The skip's line could say the variable's name.

## Instructions

- "A finding is repaired as a class" served well for refused memory: the search went on
  to HTTP/3's driver and found the same fault there, which is with its owner now.
- No sentence says that a repair which refuses something needs its honest clients listed
  before the code. The nearest is "it runs again on every repair that refuses or throws
  away input", which presumes that the list exists.

## Recommendations

1. **agent:** a library that serves a second protocol runs the first one's sweep of
   refused memory as its first test, before more features stand on it.
2. **agent:** a repair that refuses, ends or delays gets a list of the honest clients that
   do the same thing (a browser that cancels, a slow phone), a test for each, before a
   reader sees it.
3. **agent:** bytes and symbol names go into a changelog with the last commit that changes
   code.
4. **script:** `done` names its skipped tests and their reasons.
5. **script:** `probe.py --like T --link L` has L's include folders too, or its help says
   that it has not.
6. **script:** a skip for want of a curl with HTTP/3 names `VTR_CURL_H3`.
7. **code:** one function for the next deadline of an HTTP/2 connection, when the storage
   on demand opens that loop.
