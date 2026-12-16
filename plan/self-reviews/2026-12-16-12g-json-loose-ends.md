# Self-review: 12g (a)'s JSON loose ends

- Date: 2026-12-16.
- Task: four open sub-items of phase 12g (a): `json_bench_smoke`'s 112 s, a cut-off body's
  pointer, `web::json_limit<N>` (decision 0108 item 5), json's GCC 14.2 crash.
- Branch: `worktree-agent-a98b6b143fdba871e`; merged as cb8efc57.
- Lead's merge notes: merged cleanly, push pending `ci.sh deps`; no fixes after the merge.

## Process

The order the lead gave (bench first, design for review, then the rest while waiting)
worked: items 1, 4 and 2 were committed and `gate json` passed before the design OK came
back. What I would change:

- I ran the footprint diff of `json_limit` only after the code and its tests were written,
  and against a branch whose base main had moved on: the first diff was buried in main's
  unrelated throw-trace changes. Merge main first, then diff, at the first build.
- I read the HTTP/1.1 server's handling of an unread body (discarded after the handler,
  bounded by `max_body`) only after proposing the design. The design's line 5 happened to
  be right, but the lead's follow-up question about closing was answerable from
  `server.hpp`'s header comment in a minute, before writing the design.
- For item 2 I fixed the reader and the json tests, but found the hello-web twin's
  assertion of the old pointer only when I ran `hello_web_twin` at the end. A grep for
  the old expected string (`"/name"` beside "unexpected end") across `examples/` at the
  start of the item would have found it.

## Inefficiency

- The PAUSE stopped a footprint diff halfway (two images, each building main in a
  temporary worktree); the run had to be redone after the merge anyway, so nothing was
  lost but the build time before the pause.
- The `/tmp/footprint-base-*` directory of the stopped run may be left behind: a killed
  `footprint.py diff` does not remove its worktree.
- Three gates (json, web, web-json) ran their standalone builds at about 4 minutes each
  (web 216 s, web-json 250 s); json's was skipped since no CMake file changed, so I built
  json's bench standalone by hand to time it.

## Rework

- **The rename that would not have fixed the ICE.** The plan item said "renames its local
  `count`". Before renaming, I extended the research repro: the `static constexpr` local
  `desc`, read as `desc.size` in the array bound, crashes GCC 14.2 the same way beside a
  function `desc`. Any local name can collide, so the fix is a qualified variable template
  (`detail::member_count<M>`). Cause: the plan item and the research note proposed a fix
  from one observed name; a five-minute probe of the general case changed the fix. Not
  rework in the end, but it would have been, had the rename landed.
- **The lambda's +68 bytes.** `pull_body` first awaited `read_whole` through an
  immediately invoked lambda choosing between the limited and unlimited call. The
  hello_web footprint diff showed `pull_body` +38 (`.resume`) and +30 (`.destroy`) in a
  table with no `json_limit`: a pay-for-use violation. One `co_await` per instantiation
  (`if constexpr` with two await statements) brought it to +0. Cause: I assumed an
  inlined lambda costs nothing in a coroutine; the frame and its destroy path changed.
  The footprint diff at the first build would have caught it before the tests were
  written around it.
- **A surviving HTTP/2 mutant.** The h2 test's over-limit body (300 KB) was larger than
  the request's 16 KB arena, so a mutant without the streaming limit check still got 413
  (arena full). I shrank one body to fit the arena; it then still survived, because the
  HTTP/2 client declares Content-Length and the declared-length check refuses first. The
  entry was dropped; `web_pull_test` proves each check separately. Cause: I did not trace
  the test's input to the mutated line before writing the entry (tests.md says to).
- **The `json_limit` count assert** was first in `web::route`, which a table never
  instantiates (flatten pattern-matches it), so `web_refused_16` would not have fired;
  moved into `detail::placed` before the first build. The "binds no body" assert moved
  from the router to the table so `web_refused` (routes.hpp only) could test it; that
  moved `reads_body` into `detail/handler.hpp`.
- **A stale mutation `from`.** My new reader line repeated an existing entry's `from`
  text (`path_[depth_ - 1] = path_element{{}, no_index};`); lint's spec check caught it and
  I wrote the line with designated initializers.

## The work product

- `json_limit` lives in `web` under a JSON name because decision 0108 names it so; it
  bounds any body parameter. A neutral `web::body_limit<N>` with `json_limit` as an alias
  would read better; not worth doing until a second adapter exists.
- The router checks the limit in three places (declared length, streamed pieces, a body
  given whole in `take`); the third also re-checks every pulled body (always within the
  limit). Correct and cheap, but a reader may wonder why: the comment at the check says
  "a body given whole".
- `tests/text_body.hpp` replaced a body parameter that would otherwise have been copied
  into three tests.
- The reader fix costs +38 bytes in a path-tracking reader (two inlined copies of the
  path clear). One call site would save a few bytes; left as is.
- No decision record: 0108 item 5 already said what to build.

## Scripts and tools

- `footprint.py diff --symbols --base main` compares against main's current head, not
  the branch's merge base: on a branch behind main the report lists main's changes as
  the branch's. A `--base merge-base` mode (or a warning when the branch is behind main)
  would have saved one 10-minute rerun.
- `tools/lint/rewrap.py` is not executable (`Permission denied` when run as a path); I
  ran it with `python3`.
- `tools/plan.py resolve` refuses while the phase file is unmerged, and the conflict-
  marker hook checks the whole command line before any step runs, so `git add && plan.py
  resolve && git commit` in one command is refused even though the steps would resolve
  it. Each had to be a separate call.

## Instructions

- The brief's item 4 said "rename it"; the research note said the same. A plan item that
  states the fix (rather than the defect) invites the narrow fix. Suggest phrasing such
  items as the defect plus the evidence.
- tests.md's rule "trace the path its test's input takes to the mutated line" is right
  and I skipped it for the h2 entry; it cost two mutation runs.
- The worker brief says to run `footprint.py diff --symbols` "at the first build of the
  change"; I ran it after the tests. Following it would have caught the +68 earlier.

## Recommendations

- script: `footprint.py diff --base` against the merge base by default, or warn when the
  branch is behind main.
- script: make `tools/lint/rewrap.py` executable.
- script: `footprint.py diff` removes its temporary worktree on SIGTERM.
- rule (code.md): an `if constexpr` choice between two awaits is written as two await
  statements, not an immediately invoked lambda (the lambda added 68 bytes to a coroutine
  that does not use it).
- prompt: plan items name the defect and its evidence, not the fix ("renames its local
  `count`" was not a fix).
- skill (merge-worker brief): for a behaviour change in a library, grep the compositions'
  tests for the old expected output before starting (the twin's `/name`).
