# Self-review: a flush that is kept, a stop that passes no part for a whole, events together

- **Date:** 2026-12-31. **Plan item:** phase 16, decisions 0293 and 0294, after step 4.
- **Branch:** `worktree-agent-a730b7caad52f9d16`; commits 17061a45a to 85289d2ad, and the
  merge bfd693aa5 of main 9dab61449.
- **Merge:** not yet; written before it at the lead's wish, so that one merge brings all.
  What fails after the merge is not in here.

## Process

The batch grew from four items to eleven by messages. Three of them corrected an answer of
mine, and each time the cause was the same: I answered the question as it was asked, on
the fixture that I had, and didn't ask for which program it mattered.

| What I said | What was so | What would have shown it |
|---|---|---|
| "The two ways in which a flush lies don't happen in HTTP/2" | A flush said true while TCP kept the bytes for the end of its turn | `holding_stream` took `io::write` for "gone". One case over the native stack, which I wrote only after the lead's second message |
| An upload that the stop cut, and whose handler wrote nothing, gets a 503: repaired | A handler that had written a part (an echo, as in our own guide) still ended as a whole 200 | The list of what a handler can have said when its read fails: nothing, a part, a status, a trailer, `finish()`. I had the first row only |
| Step 4 is green on both compilers | `web_server_h2_memory_test` had failed on linux-clang since bb68570ce | web-server's set on linux-clang. I ran `http2`'s there and web-server's on linux-gcc |

The second is the dearest: the rule was built twice, over two versions of HTTP, with 9 and
10 mutation entries the second time. The worker of `http` found both halves by reading,
and the lead carried them to me.

## Inefficiency

- The merge of `http`'s batch was waited for. What needed it was one line of a test and
  one mutation entry; all else was done before, and its checks run a second time now.
- `event_writer::flush()` stood in a table of functions, so each program with events
  linked it: 2,672 bytes. I measured the image after the commit and not at its first
  build, so the repair was a commit of its own (caa0cb1ca).
- I gave `check.py test` names that don't exist (`hello_web_twin_test`) instead of asking
  `check.py list` first.

## Rework

- The three conditions in HTTP/2's `flush()` and rooms whose mutants lived on main (#401,
  #414, #415) were not missing tests. Since step 4 another line did their work, so they
  went with their entries. That is the case of `tests.md`, "a second guard ... reruns the
  old guard's entries", and step 4's merge had passed without that run.
- The mutant of the event's flush lives when HTTP/2 alone is asked, since HTTP/2's flush
  sends by itself. The case for HTTP/1.1 had to wait, and the gap stood in the commit
  message, in the brief and in a file with the entry ready. That worked: after the merge
  it took one edit and one run.

## The work product

- `body_reader` notes what the handler has said at the first failed read, and the server
  compares at its end. HTTP/2 and HTTP/3 have that code twice, some thirty lines each,
  and HTTP/1.1 has a third form. One small type in `http` would hold the rule once. Worth
  doing when one of them is next opened.
- HTTP/3's awaited `flush()` still says true too early. The guides say so; it is the next
  item.
- Step 7 as a design, without code, saved a second sender in each connection. The table
  "where does the loop stand when the flush comes" decided it: in two of its rows the
  promise can't be kept.

## Scripts and tools

- The count of system calls for one event to 100 listeners came from a program in the
  scratch folder. Main now has `uring`'s own counter, which would have done it; a test
  holds the HTTP/1.1 number, and those of HTTPS were counted by hand.
- `check.py list --users NAME` prints the test commands for linux-gcc and the images. It
  doesn't say which of them a change of frames must also run on linux-clang.

## Instructions

- `vtr-worker.md` has "A change to a type in every coroutine frame ... runs every
  `*_runs` example". A call that stops taking a frame on one compiler (`io::write_all`
  replaced by the stream's own `write`) is not such a type, but it changes what a test
  that refuses memory can refuse.

## Recommendations

- **Rule** (`tests.md`): a stand-in for a layer that may hold bytes tells each level
  apart, `io::write` too, as TCP does; before a question about a flush is answered with
  "doesn't happen", one case runs over the native stack.
- **Rule** (`protocols.md`): what a handler can have said when its input fails (nothing, a
  part, a status, a trailer, an explicit end) is a list, and each row has its answer.
- **Agent** (`vtr-worker.md`): a commit that adds or takes away a coroutine frame on a
  path where a test refuses memory runs the `*_memory` tests of the users on linux-clang.
- **Script** (`check.py done`): when a commit adds a line that sets a flag which an older
  entry's line also guards, nothing says so today. `mutate.py --near-hunks` doesn't reach
  it, for the lines lie far apart. A list of the entries that read the same member would.
- **Code:** the rule of the failed read in one type of `http`.
