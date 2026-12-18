# Self-review: 12g small-items sweep

- Date: 2026-12-18. Task: a sweep of the small open sub-items in 12g parts (b), (e) and (i).
- Branch: worktree-agent-aa0c7de0cf00e7c61, final commit 13b0709e; merged on main by the
  lead with no merge notes.
- Closed: the mirrored `path_txt`, the pulling HTTP/2 handler's peer test, the mirrored
  TLS client helpers, the hosted `lease_resolver` test (before a lease too), and the
  fetcher following the twin's lease. Found larger: the streamed request's peer and the
  `id:` field on `/log`.

## Process

- Reading every candidate item before starting the first one paid off. The SSE `id:`
  item looked cheap in the brief, but reading `events.hpp` showed `event_writer` has no
  request field. Ordering by cost put it last, so the time spent on it was reading, not
  building.
- Running `cmake --preset` for both compilers in the background at the start meant no
  test waited on a configure.
- The `lease_resolver` item said "no test". Moving the template into a common header gave
  a hosted test in seconds instead of a new UEFI image. Next time, ask first whether the
  code under test can move to where a hosted test reaches it, before designing a QEMU case.

## Inefficiency

- I ended turns while short QEMU and build jobs ran, because of the rule to edit only
  Markdown while a build runs. That rule is right, but turns were spent waiting where the
  next item's reading could have filled them. I did fill some of them that way.
- `check.py test NAME "TEXT" -p PRESET`: putting `-p` before the filter failed once
  (an argparse error). The order is test, then filter, then options.
- `rewrap.py FILE LINE` on a plan line I had just written turned one sentence into an
  odd two-line split with a deeper hanging indent; I fixed it by hand. It seems to treat
  a `- [x]` line whose text ends in a backticked name as its own item.

## Rework

- None after the merge. One plan sub-item cited `run_streamed`, a name I had not
  checked; I corrected it to `run_streaming` before committing. Grep a function name
  before citing it in the plan.

## The possible dangling head: what I saw, and a correction

The sub-item I added under (i)'s `id:` item says that the head's field values may dangle
after http's drop watcher gives `in` back. Where I looked:

- `libraries/net/http/include/vtr/http/detail/server_head.hpp:441-454` (`watch_peer`):
  a failed read leaves `in` with the buffer the read gave back. On a converted stream's
  throw (line 448, `catch (const vtr::failure&)`, "its buffer went back"), `in` was moved
  into the read at line 446 and is not restored.
- `server_head.hpp:457-466` (`start_watch`) starts that watch for a streamed request
  without a body, before `h_->stream(head, body, out)` at line 533.
- The views that would outlive it: `web::router::stream` reads `head` after the watch
  starts (`libraries/net/web/include/vtr/web/router.hpp:323` `event_index(head)`, `:327`
  `head.method`), and any Last-Event-ID view kept in an `event_writer` would too.

The correction: two comments in the same file say the head does not live in `in`.
Lines 336-338 say "the handler holds no view of it: its head is in the arena", and lines
522-523 say "`head` ... are in arena_ until this request ends". If those are true, the
head's views do not dangle, and the sub-item's caution is unfounded. I did not confirm
either way: I did not check whether the parser copies field values into the arena or
only the `request_head` struct. The next worker should check that (the parser's field
storage on the streamed path) and then reword or delete the caution in the plan.

## The work product

- `sim/tls_client.hpp` takes the clock as a template parameter only because the two twins
  used different clocks (`uptime_clock` against the pinned authenticator, a wall clock
  against the test root). One wall clock for both would be simpler. I did not change it,
  so the twin's behaviour stayed the same.
- `lease_resolver` now names its host type, so two symbol names in `hello_web` changed
  (+0 bytes).

## Scripts and tools

- I wrote commit messages to scratch files and ran `git commit -F` six times. Nothing to
  add there.
- A tool to "list the expected survivors whose `why` cites a plan item" would have found
  the candidate entries this sweep killed (the http2 pulling entry, the
  `uefi_routes.hpp` report) without grepping each spec. Proposal: `mutate.py --survivors
  [--grep TEXT]`, printing spec, index and `why`, one line each.

## Instructions

- The brief listed "the stale mutation entries rerun" as a likely cheap candidate. The
  plan item itself records about 5.3 h of compute, so it cannot be cheap. A sweep brief
  should leave out items whose own text records a cost over the tier.

## Recommendations

- plan: confirm or remove the dangling-head caution under (i)'s `id:` item (above).
- script: `mutate.py --survivors [--grep]`.
- prompt: sweep briefs drop candidates whose plan text gives a cost over an hour.
- tool: `rewrap.py` on a single new plan line should keep the item's own hanging indent.
