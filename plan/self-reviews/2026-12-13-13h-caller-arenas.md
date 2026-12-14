# Self-review: caller-specified arenas (13h C4)

## 1. Header

- Date: 2026-12-13.
- Task: plan/phase-13h-workability.md, C4's sub-item "Caller-specified arenas", the
  owner's direction that every request and response has an arena the caller supplies.
- Branch: `worktree-agent-a5243a8ee29610bd3`, last commit c97c2d61. Merged as 8092b9c9.
- Lead's notes: no conflicts; docs_check, source_lint and size pass after the merge. The
  lead accepted the arena source as an argument rather than a `server_config` field.

## 2. Process

The order I worked in:
1. The allocator concepts.
2. The parser.
3. The http server.
4. Both http clients.
5. The tests.
6. The example callers.
7. http2, server and client.
8. A full-tree build to find the remaining callers.
9. READMEs, mutations, linux-clang, gates, merge.

What I would change:

- **Find every caller first, from the API's names.** The callers of `client::receive()`
  were found one at a time: in the examples, the reverse proxy, https_h2,
  `http2::client_response::field_storage`, and the benchmarks and fuzz targets. The first
  full linux-gcc build (733 s) was the real search. A
  `git grep -n 'receive()\|field_storage\|span_arena&'` at the start would have listed
  them all in a second.
- **Design http2 together with http.** http2's adapter came last. It forced the
  `held_arenas` holder to move from `http::detail` to a public template shared by both
  servers. It also forced a second argument order: http has frames then arenas after
  `stop`, while I first gave http2 `arenas, stop`, then reordered it. Doing both servers'
  signatures in one pass would have saved an edit-build cycle and a rename pass.
- **Run the lint ratchet before writing overloads.** Adding overloads of `connection`,
  `serve_connection` and `serve` that copied the old one-letter parameters (`s, t, h, l`)
  raised the count of the `short-name` ratchet. 46 failures in five files came back at
  once; I fixed them and then ran `--prune`. The worker file says to run source_lint
  first, which I did, but only on the headers' sizes.
- **Test the release points with a source that lends one arena at a time.** I wrote the
  release tests only after mutations survived. Two of them (the http per-request release
  and http2's release before the body is sent) then needed an `at_once = 1` source.
  Making "lends one at a time" a parameter of the test source from the start would have
  killed both mutants the first time.

## 3. Inefficiency

The lead counts 7,150 s and 491 calls. The bulk, from my notes:

**Builds, about 3,700 s:**

| Run | Time |
| --- | --- |
| First linux-gcc tree build, to find callers | 733 s |
| First linux-clang tree build, wasted (see Rework) | 1,583 s |
| Second linux-clang tree build | 160 s |
| `ci.sh build-test linux-gcc` | 954 s |
| `ci.sh build-test kvm-x86_64` | 219 s |
| Targeted test builds (10 to 140 s each) | the rest |

The machine's load was 13 to 22 throughout. Another worker (F6) was rebuilding presets.

**Gates, about 900 s:** each of http, http2 and allocators ran twice. The first run
failed only on clang-tidy's `bugprone-use-after-move` in allocators_test. That check
takes 22 s with `check.py lint`, so running it before the first gate would have saved a
full gate cycle (about 450 s).

**Mutation specs, about 1,000 s:** four specs, 86 entries. Each entry rebuilds one test
binary, and most rebuild http_test or http2_adapter_test (5 to 20 s each). On top of that
came the reruns of single entries after fixes.

**Calls:**
- About 60 were reading and re-reading files after `lint --fix` or a gate reformatted
  them, plus Read before Edit in the worktree.
- About 40 were a compaction's worth of re-establishing context.
- Writing http2's frame-by-frame peer took about 20 calls to find the connection's
  write API and event fields, read from the header.
- Each call that tried a shell write into the scratchpad was refused by the hook (the
  scratch fixture extraction) and redone through Read and Write.

**Waiting:** three times I had nothing to do but wait for a background build, with
nothing safe to run in parallel: the mutations edit sources, and the gates reformat.

## 4. Rework

- **The linux-clang tree build was corrupted by a concurrent mutation run, 1,583 s
  lost.** I started the allocators, http2 and http mutation specs while the clang build
  was compiling the same tree. `mutate.py` rewrote `arena.hpp` while clang read it. The
  build failed with "no template named 'arena'" and a frontend crash (exit 135), and the
  whole build was redone.
  - Cause: I knew the rule ("don't run gate or lint --fix while mutate.py or a build of
    the same tree is running") but read it as covering the gcc tree only. The source
    files are shared by every preset.
  - A check: `mutate.py` could refuse to start when a ninja for this checkout is running
    (it has the checkout path), and `check.py build` likewise when `mutate.py` holds the
    tree.
- **The tidy failure** (see 3). The test checks a moved-from `owned_arena` on purpose. It
  needed a `NOLINT` with the reason.
- **A test bug in http2.** I compared `sl.text()` against `rs[0].body_size`, but
  `sl.text()` uses the slot's own copy of the response, which is never filled. My
  assumption was wrong: the vector of responses holds copies.
- **The http2 argument order** (see 2).
- **Two mutants survived; both needed new tests.**
  - http server: the `arena_.release()` after a request. The next request's
    move-assignment gives the old arena back anyway, so only a source that lends one at a
    time tells the difference.
  - http2 server: `c->arena.release()` after the HEADERS. The stream's context gives it
    back when the response ends, so only a response still sending its body tells the
    difference.
  - Pipelined trailers: the test checked only the trailer string, not that the read
    failed.
- **Two mutation entries of mine were invalid as written.**
  - `return n;` made `empty_last` unused under `-Werror`, so the mutant did not build.
  - A filter named a test case by a phrase not in its name.
  - Both were caught on the first spec run.

## 5. The work product

- **API.** `arena_ref` and `owned_arena` hold up. `request::arena()` returns an
  `arena_ref` by value, which is cheap and works for http2 too.
  - Weakness: `allocate(n, align)` returns `void*`. Every caller writes the
    `static_cast` and placement new, as `store_head` in http2 does.
  - A `make<T>(args...)` and a `copy(string_view)` on `arena_ref` would have shortened
    http2's `store_head` by a third, and 12d needs both (see 8). Worth doing with 12d.
- **The default size is too tight for handler allocations.** `default_arenas` is
  `max_head + max_trailer + 64`. A head near its budget leaves a handler almost nothing.
  The tests pass only because their heads are small. A router that decodes into the arena
  will hit this. It needs a `handler_room` (a template or constructor argument of
  `default_arenas`) before 12d. Not worth doing until 12d says how much.
- **Streaming handlers and the arena.** A streaming handler cannot take the arena today,
  because its trailers arrive after the handler started and go into the connection's
  `arena_`.
  - To allow it: on `take_arena()` the connection keeps an `arena_ref` to the arena it
    gave away (16 bytes in the connection, not in a frame) and parses the trailers into
    that.
  - The cost is a lifetime rule: the handler must keep what it took until the body's
    empty read. A handler that releases it early would have the trailers written into a
    returned arena.
  - That needs either the rule in the contract (checkable in debug builds by poisoning,
    as the tests do), or `take_arena()` that only becomes effective at the end of the
    body. The second is safer and costs one flag.
  - Worth doing when 12d's streaming routes exist. Today no caller needs it.
- **File layout.**
  - pipeline.hpp is at 1293 of its 1297-line entry, and client.hpp's header-bodies count
    is at its limit. I moved bodies to `detail/` to make room.
  - The next change to either will have to move more. The pipelined client's receive side
    (`receive`, `wait_continue`, `drain_head`) is the seam.
- **Tests.**
  - http2_adapter_test grew to about 900 lines with the frame-by-frame peer (`raw_peer`,
    `post_with_trailer`, `answer_with_trailer`). That peer belongs in
    `tests/harness.hpp`, beside the scripted peer that is already there. A move, worth
    doing in the next http2 change.
  - http_entries_test and http2_adapter_test each have an arena source that counts and
    fails at the k-th allocation (`test_arenas`). Two copies of the same fake should
    become `vtr/allocators/testing/arenas.hpp` before a third use (12d will be the third).
- **Pay-for-use.** The default holder stores `block_arenas` by value (8 bytes). A given
  source is held by pointer. I did not measure footprint or frames for a connection with a
  custom source. The claim "the default adds no code when a source is given" rests on the
  template: `held_arenas<S, default_arenas>` never names `default_arenas`' constructor.
  No footprint gate checks it.

## 6. Scripts and tools

- **Stale mutation entries.** Three were broken on main before my work:
  - http2's accept-backoff entry, broken when the `valid()` expression was reflowed.
  - The pipeline's early-final entry, broken when that code moved to
    `detail/pipeline_read.hpp`.
  - The server's hold entry, broken when `consumed` became `b.consumed` and the line was
    rewrapped.

  Why unnoticed: nothing runs a spec unless someone touches the component and remembers
  to. A spec run takes minutes, and an entry whose text no longer occurs is reported
  INVALID only when it runs. Formatting and moves change the text without changing
  behaviour, so the author of the move has no reason to rerun the spec.

  The check: `mutate.py --check-specs [PATHS]`. It reads every `*mutations.json`, and for
  each entry checks that `from` occurs exactly once in `file`, that `test` is a
  registered ctest name, and that `filter` matches at least one `TEST_CASE` in that
  test's sources. It needs no build and runs in about 1 s for the tree. Run it in
  `ci.sh deps` (or `check.py lint`). Output: one line per bad entry ("spec:index: from
  occurs 0 times in file"). It would have caught all three entries on main, and my own
  filter typo, before a 10-minute spec run.
- **Callers of a changed API.** I ran `git grep` for the old names several times, by
  hand, with patterns I had to refine. `check.py build -k` lists callers only after a
  full build (733 s here). A `tools/api/callers.py NAME...` that greps the tree, minus
  build/ and plan history, for each name and prints "path:line" grouped by component
  would have saved the build used as a search.
- **frames.py:** the binary path is `build/<preset>/vtr/http/http_test`, not under
  `libraries/`. My first attempt used the wrong path. `frames.py list` could accept a
  test name and look it up through `check.py list`.
- **check.py gate:** it runs tidy, then everything else, and reports FAILED at the end
  even when tidy is the only failure. Its summary line could name the failing steps, so
  a rerun can be `check.py lint` alone, not the gate.

## 7. Instructions

- vtr-worker.md: "`gate` and `lint --fix` rewrite files: don't run them while `mutate.py`
  or a build of the same tree is running." The rule is right, but it misses the converse
  that cost me 1,583 s: don't start `mutate.py` while any preset's build of the tree is
  running. It could say "any preset's build": the presets share the sources.
- The plan item said "the composition supplies an arena source in the server's config".
  That conflicted with its own pay-for-use line. I resolved it as an argument and
  recorded why in the tick text; the lead accepted. A plan line that fixes a mechanism
  ("in the config") rather than a property is worth flagging when the item is written.
- The rule that one-letter parameter counts are ratcheted per function name applies to
  every overload added. That is not obvious: adding an overload that mirrors an existing
  signature fails lint. code.md's Names section could say so.

## 8. Recommendations

- **script:** `mutate.py --check-specs`, run in `ci.sh deps`: every spec entry's `from`
  occurs once, its test exists, and its filter matches a case. No build.
- **script:** `mutate.py` and `check.py build` refuse to run while the other holds the
  same checkout.
- **agent (vtr-worker.md):** "don't run mutate.py while any preset builds this tree", and
  "grep for an API's callers before the first full build".
- **code (allocators):** `arena_ref::make<T>()` and `copy(string_view)`; move the counting
  and failing arena source used in two tests into `vtr/allocators/testing/`.
- **code (http, before 12d):** room for handler allocations in `default_arenas` (a
  `handler_room` argument). Today it is the head and trailer budgets plus 64 bytes.
- **code (http, with 12d's streaming routes):** `take_arena()` for streaming handlers,
  effective at the body's end, with the trailers parsed into the arena taken.
- **plan (12d):** the router needs more than `request::arena()` gives it today:
  - room in the arena beyond the head (above);
  - typed allocation (`make<T>`, `copy`);
  - a stable `web::arena` type to bind to: `arena_ref` is a value, not an object a
    handler can take by reference;
  - the same arena for streaming handlers (`body.arena()` exists, but not taking it);
  - a mark and rewind for failed binding attempts, so a rejected route's decoding is not
    kept.
- **code (http2 tests):** move the frame-by-frame peer into `tests/harness.hpp`.
