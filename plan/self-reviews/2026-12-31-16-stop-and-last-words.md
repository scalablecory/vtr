# Self-review: a stopped HTTP/1.1 server loses no last word

- **Date:** 2026-12-31. **Plan item:** phase 16, the repairs that decision 0294's step 2
  asks for before its loop ("Rooms over HTTP/1.1", the stop), for every kind of handler.
- **Branch:** `worktree-agent-af94f42031dee2048`, f6554193b to 9443aabca.
- **Merge:** 9dab61449 (round t352), no conflict and no fix by the lead.

## Process

- The batch began as two faults in a design for something else, found by its reader. It
  was right to take them out of that design and merge them alone: the rule for the stop
  changed several times while it was built (`linger`, one `write_timeout`, a send under
  way cut or not, `cut`), and none of that had to be undone in rooms.
- **A test that is green on the old code proves nothing, and three of my first four
  were.** The last word was lost only when the text was larger than the windows, and over
  native TCP only at some sizes (80, 160, 180 and 260 thousand bytes). I wrote the
  repair's tests from the repair's reason, where the fault's conditions were needed: how
  much is in flight, who has taken it, when the client reads. A sweep over sizes, run on
  the old code first, would have been the first test.
- The same fault came back with a mutant. The awaited flush in `finish()` survived two
  cases written for it: a client that reads after 1 s is covered by the linger, and with
  60,000 bytes the last send was still under way. Only a sweep from 30,000 to 60,000 in
  steps of 2,000 reached the line. Both times I guessed one number.
- The list of callers that pass a token which may be requested already was made before the
  streams changed. It named every place that would have gone silent, and nothing of that
  kind was found later.

## Inefficiency

- The gate's early, lint and release parts took 8 min 9 s with their standalone builds,
  for a batch whose risk was in timing, not in includes.
- The image's size was measured again after each round, since each repair after a reading
  added bytes (2,176 more at the end, 3,632 in all on kvm-x86_64). One measure after the
  last repair, and one at the first build, would have said the same.

## Rework

- Two cases of `web_server_password_test` expected silence where the client now gets a
  503. I had looked for callers of what I changed, and not for tests of the old answer in
  the component above. The component set found them, after the commit.
- The rejection's test first used a pipe of 50 bytes and showed another fault (the 503 in
  one write, now in the plan). It tests a request that comes after the stop instead.
- The refusal of each frame in turn asked for at least one refusal. Clang puts those
  frames into their caller's, so there is none to refuse there. `elides_awaited_frames`
  was in the fixture already.
- A CHANGELOG line went into a second commit: `rewrap` had moved the words that my Edit
  quoted, the Edit failed, and I had put the commit into the same round of calls.
- A commit message had the wrong count of killed mutants. I had counted from memory.

## The work product

- The connection now has five members about its end (`sending_`, `sends_until_`, `kept_`,
  `idle_`, `abort_`). Each has its reason and its test, but which combinations exist is
  written only in the plan's table. Rooms add a list that ends and a source for the
  handler's stop. One type that owns "how this connection ends", with these five inside,
  is worth trying with the loop, and not before it.
- `idle_` says "waited for a first byte". A client with half a head also has no answer to
  lose, and lingers up to a second. In the plan.
- A server on `http` itself can now take 30 s to end when a client reads nothing. That is
  the price of losing no word, and `server_config::cut` is how to pay less. A person who
  doesn't read the guide meets the 30 s first.

## Scripts and tools

- A sweep over sizes for a body with a slow reader was written by hand in more than one
  test. A helper in `http_fixture.hpp` that runs a case over a range of sizes, and prints
  at which it failed, would have saved the two wrong guesses.

## Instructions

- "Every behaviour you add or fix has a named test that fails without it" was kept only
  in the end, by going back. `vtr-worker.md` asks for a new mutation entry to run beside
  its test; it doesn't say that the new test runs on the old code before the repair is
  written.

## Recommendations

- **agent:** a test for something lost runs on the old code before the repair, over a
  sweep of sizes and delays. The one number that fails is then kept, with its neighbors.
- **agent:** who changes what a client gets at an error greps the tests of the components
  above for the old answer, silence included.
- **code:** the five members in one type, with rooms' loop.
- **code:** the sweep helper in `http_fixture.hpp`, at its next use.
