# Self-review: HTTP/3's awaited flush, and how its requests and its server end

- **Date:** 2027-01-01. **Plan item:** phase 16, decision 0293's flush over HTTP/3, `cut`,
  and nine faults that a reader found in them.
- **Branch:** `worktree-agent-a730b7caad52f9d16`, 9cd6971fd to 38481f0d0, and the two
  repairs after it (4f8f02872, b0eed100e).
- **Merge:** 05b0be55a (round t356). No conflict, no fix by the lead. The batch had been
  held back once, for the reader's seven faults; two more came from the second reading.

## What would have found the use after free without a reader

One line in a test that we had. 66df08bc5 made the fault: a head that could not go was
answered with 503 at once, which freed the request under its running handler. The same
commit brought `http3_late_status_test`, which refuses each piece of memory in turn, so
the faulty path ran in it. Its handler never looked at its request after the first write.

Tried on a copy of that commit, linux-asan, the same test twice:

| The handler of `/steps` | Result |
|---|---|
| as it was | 3 cases pass |
| compares `head.target` after its first write | `use-after-poison` in the handler |

- No client with a small section size was needed: refused memory reaches the same line.
  The small section size is how a stranger reaches it, which makes it serious, not
  findable.
- asan alone was not enough, as the lead says: the first row. I had not run it either.
- So a handler in a test of faults uses, after each call, what it was lent: its head, its
  arena, its body. Both late-status tests do that now for the head.
- The question that would have prevented it is one of the worker rules already: who else
  holds this? I had replaced `reset()`, which keeps a claimed record, by `refuse()`, which
  does not, and compared only what the client sees.

## Process

- **The table came after the code.** For the server's end I drew the table of slots
  against ends only for the repair. It covers three holes: a new client, a closing period
  that the client chooses, a close that a full socket refuses. It didn't show the fourth,
  a send that never ends, for its columns were connections. A wait of the driver needed a
  row too.
- **The repair of a class was done for one member.** I repaired the unread body where the
  client still sends. That it may have arrived whole was the reader's next find. Writing
  the cases as a product (when the body arrives, how the request ends) then gave two ways
  more that nobody had named: a client that cancels after its upload, and octets held for
  the head's reader after an abort.
- **Right:** to ask for the reader although all was green.

## Inefficiency

- linux-asan, linux-clang, windows-clang and the images ran again after each round of
  findings.
- The Windows set cannot be asked for by component: two programs of `quic` don't link
  there. I composed the list of names from ctest's files twice, and once it was empty.

## Rework

- Seed 140 of the lossy line never completes its handshake at 20 % loss. I took it for my
  repair's fault and compared all settings before I saw that it has none of them.
- I wrote into the plan that a full socket on Linux holds a send, then took it out as
  unproven, then put it back as read in the code. The reader's page had said it with the
  line; I should have read that page again before the first edit.
- 22 of http3's mutation entries went stale with the seven repairs, 7 with the last one.

## The work product

- `remove()` and `drop_claimed()` refuse the rest of a body themselves, so no caller can
  forget it. Before, each caller did it for itself, and not all did.
- The server's end has a deadline of its own, and two special cases of the common timer
  went with it. It costs hello_web 816 bytes of code together with the other repair.
- A claimed record can still be freed by whoever clears `claimed` first. Only `release()`
  does so now, by convention and a comment. A type for the claim, which the run holds,
  would make it impossible; worth doing when the record is next changed.
- The suspended send was tried with a socket made for it, not with a full buffer of Linux.

## Scripts and tools

- `check.py test --component-set NAME -p windows-clang` should leave out what doesn't link
  on that preset and name it.
- The tests of an old commit with one line changed: `git archive` into `build/`, a
  configure and one target. `tools/probe.py --at` takes headers only.
  A `check.py test NAME --at REV [--with FILE]` would answer "would this test have found
  it?" in one call.
- The hook against shell edits refuses inline Python and redirects into a copy under
  `build/`, which its own message allows.

## Instructions

- "Code that changes who owns, frees or ends something runs its component's set on
  linux-asan" is right, and not enough by itself: see above.

## Recommendations

- **rule** (`.claude/rules/tests.md`): in a test that refuses memory or injects a fault,
  each handler or callback reads what it was lent after every call that may fail, and the
  test runs on linux-asan.
- **rule** (`.claude/rules/code.md`, the table of ends): each wait of a loop is a row of
  it, not only each object.
- **code:** the claim on a request record as a type.
- **script:** `check.py test NAME --at REV`; `--component-set` on windows-clang.
