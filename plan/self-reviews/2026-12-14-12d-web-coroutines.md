# Self-review: 12d web coroutine handlers

- Date: 2026-12-14
- Task: `web` sub-item "coroutine handlers (M)" in `plan/phase-12d-application-libraries.md`
- Branch: `worktree-agent-a4202c80a821718a5`, last work commit `f83e3746` (main merged in)
- Merge: fast-forward onto main. The lead's notes: decisions (91), docs_check,
  source_lint and `ci.sh deps` pass after the merge; nothing to fix.

## 1. Process

The order was: read the code, design, change `http`, then `web`'s core. Next came the
router-level tests, the tests through the connection, lint, mutations, documents, the
gates and the merge. With the deliverable known, I would change three things.

- **Lint the first new header before any test exists.** `source_lint.py` found six
  one-letter names (`h`, `o`, `a`, `r`, `w`, `b`) and an out-parameter (`current`) only
  after both test files were written. That cost a rename pass over two tests and a
  header. The agent file says to lint a new component's first header and first source
  file; that holds for a new header in an existing component too.
- **Build the standalone configuration of `web` once, right after the first web unit
  compiled.** GCC's `-Wmismatched-new-delete` fires only in `build/standalone/web`: g++-14
  with no build type, a different flag set from linux-gcc's `-Og`. It surfaced in the
  first `gate web`, after about 6 minutes of other steps, and the rerun took another 6.
  A `cmake --build build/standalone/web` early would have taken 40 s.
- **Write the frame-comparison test first.** It is the claim the item exists for. It
  also showed the arena-used check off by 16 bytes, and that check is what the numbers
  in the README and decision 0102 come from.

What went right was reading `server_head.hpp` (`respond`, `stream_request`) before
choosing where the kind lives. Seeing that the buffered path already had everything
except an await made the `http` choice obvious. It also led to the router returning an
awaiter instead of being a coroutine. Every test of the core passed on the first build
on both compilers.

## 2. Inefficiency

- **Two full `gate web` runs**, about 6 minutes each, for one warning only the
  standalone build shows (section 1).
- **The post-merge retest** ran both presets and `ci.sh deps` in one foreground command,
  over 3 minutes; it was moved to the background and cost a turn. It should have been a
  background job from the start.
- **The mutation run**: 17 entries in one background job, about 15 minutes, each entry
  rebuilding one test. That is fine, but one entry survived because I filtered it to
  `web_serve_test`, where only one request runs and `current_` is already right. One
  more run was needed against `web_coro_test`. I knew from the design which test
  distinguishes the case and still picked the wrong filter.
- **Small compile failures, each a rebuild of 5 to 40 s:** a `-Wshadow` from naming the
  new parameter `out` in a function whose `constexpr` lambda has an `out`, a missing
  `<vector>`, and `clock_ref` in the wrong namespace.

## 3. Rework

- **`-Werror=shadow` on `invoke(Out& out, ...)`.** Cause: I added a parameter without
  reading the whole function body; `depth_of`'s lambda declares `out`. Renamed it to
  `started`.
- **The 502 reason was "Status".** Cause: I assumed `http::reason_phrase` knew the
  gateway statuses. It knew 503 and 505 only. I added 502 and 504 with a test, which the
  example needs anyway.
- **`b.arena_used >= s.arena_used + 4096` failed by 16 bytes.** Cause: the small handler's
  frame holds a witness the big one does not. Relaxed to `4096 - 64`, with the reason in
  a comment.
- **The short-name and out-name lint pass.** Cause: lint ran late (section 1).
- **`-Wmismatched-new-delete` in the standalone build.** Cause: a class-scope placement
  `operator new` template paired with a plain `operator delete(void*, size_t)`, which
  GCC flags when it does not inline them. coro's `frame.hpp` already forces both inline
  (`VTR_ALLOC_FORCE_INLINE`). I would have found it by copying coro's operator
  declarations whole rather than their bodies.
- **The decision's Governs line.** I first listed two `http` files. `decisions.py
  check` wanted `libraries/net/http/`, because the README and CHANGELOG cite the
  decision too.
- **The lead's merge needed no fixes.**

## 4. The work product

- **API.**
  - `handler_task<T>` plus `awaited_response` is small, and the router adds no frame.
    The rule that a coroutine handler takes `web::arena&` or `const http::request&` is
    the one burden. The time-fetch handler needs the arena for its answer text anyway,
    so it is natural there; a handler like `ping` that awaits only a timer must still
    name the arena.
  - The alternative, a per-core "current request arena" read by `operator new(size_t)`,
    would lift the rule. I rejected it as hidden state (decision 0102, Alternatives).
    Worth revisiting only if the example reads badly.
- **`awaited_response`** has four "for the router only" members (`hold`, `record_route`,
  `failed`, `frame`/`response`). Friendship with `detail::finish_route` and the router
  would hide them. Not worth it before the API settles.
- **`invoke`.** It still does bind and call in one function; the coroutine branch is
  separated by `if constexpr`. The plan text said "split into bind and call". The
  ordering it wanted holds: the frame is allocated after the binding, and a failed
  binding rewinds before any frame exists. A real split would need the bound tuple
  returned, with its type per route. I judged that not worth the template weight, and
  the tick says so implicitly. `invoke` is near 150 lines; the next change to it should
  split it.
- **File layout.**
  - `handler_task.hpp` (about 250 lines) holds the task, its promise and the awaiter.
    That is fine.
  - `web_serve_test.cpp` duplicates about 60 lines of `http`'s test fixture: the run
    loop, `read_all` and `exchange`. The host compositions' simulated twin will need the
    same loop a third time. Extract it then into a testing header (`vtr/sim/testing/` or
    `vtr/exec/testing/`), not now.
- **Frames.** `respond_awaited` is 1,080 B under GCC. 384 B of that is `http::response`
  and 160 B is the `reply` in the promise, plus the awaitable. That is acceptable, but
  `reply` is held twice (a local in the 503 path, and the promise). Returning
  `reply{.error = ...}` directly might save 160 B. Measure it, not urgent.
- **Decision 0102** says what it should. Item 6 (`request::stop()`) is a small API
  addition to `http` that the owner may want to look at separately.

## 5. For the next worker: hosts, `vtr_app`, a client by name, hello-web

### What `http::client` offers today
- It takes an already connected `Stream&`, the timers, a buffer pool, a config and
  stats. There is no `connect`, no name and no address.
- One request at a time. Any failure leaves it broken: you close the stream and make a
  new client.
- Deadlines on every read and send, set in `client_config`.
- So the time fetch is: get a stream, make a client on it, then `begin` / `finish` /
  `receive(arena)` / `read()` until empty. `web_serve_test`'s `fetch` handler is exactly
  this, with the client in the application state and the stream made by the test.

### What the upstream in application state should look like
The application file should see one object, say `upstream`, with a coroutine
`fetch(path, arena, stop)`. It returns the body (in the arena) or an outcome:
`not_found_name`, `resolve_timeout`, `connect_failed`, `bad_response`. The handler maps
those to 200, 502 and 504. Don't hold a long-lived `http::client` in state: it breaks on
any failure and is single-flight. Two concurrent requests to `/now` would share it. Make
one per fetch, or a small pool.

- **Linux host (io_uring):**
  - Resolve with `dns::resolver` over `uring::udp_socket_source`, as `sntp-tool` does,
    with the server read from `/etc/resolv.conf` (in `hal/`, as the plan says).
  - Connect with uring's TCP connect to each address in turn, then run `http::client` on
    the stream.
  - The connect and the client's frames: pass `std::allocator_arg` with the request's
    arena (`arena.ref()` works as an allocator?). Check that `arena_ref` satisfies
    `frame_allocator_source`; I did not. Otherwise, under GCC, they come from the
    default pool (decision 0102 Consequences).
- **UEFI host (native stack):**
  - The same resolver over the netstack's UDP socket source, with the server from the
    DHCP lease's option 6.
  - The netstack's TCP connect, then `http::client`.
  - The lease can change or not exist yet. The host should hand the app a resolver that
    reads the current server at each lookup, and refuses (an outcome, not a throw)
    before the first lease.
- **Shape:** put the "connect by name" part in a small generic type over (resolver,
  stream source, timers): `http::connector` or the plan's "client that connects by
  name". Each host instantiates it with its own sources. Then the app file names a host
  string and never a socket API.

### Where resolution and the 502/504 mapping live
- **Resolution:** in the connect-by-name piece, generic and in `http` or a new small
  component. Not in the app. Not in the host beyond choosing the resolver's server and
  sockets.
- **Failure classes:** that piece reports them distinctly (name not found, resolver
  timeout, connect refused or timed out, response failure) as values: they are
  outcomes the caller's control flow handles (decision 0096 item 4).
- **Status mapping:** in the application's handler, because "a name that does not
  resolve answers 502, a resolver timeout 504" is the example's policy, and it must show
  on the one screen. It is a `web::result<std::string_view, web::status_of<502>,
  web::status_of<504>>` (`reason_phrase` knows both now).
- **Stop:** pass the handler's `io::cancel_token` (the connection's stop) into the fetch,
  or a server stop waits out the resolver's and client's deadlines.

### What to watch for in the simulated twin
- **Two arenas sizes.** Under Clang the client's coroutines (`receive`, `read`,
  `finish`) are elided into the handler's frame, which lives in the request arena. In
  `web_serve_test` the arenas are 16 KB for that reason; the default `handler_room` (1
  KB) plus the head will not hold a fetch handler's frame. The host must size its arena
  source for the largest handler frame, measured on Clang. A too-small arena answers 500
  silently. Count `router_stats::no_room` in the twin and assert it is 0.
- **Shared pools.** In `web_serve_test` the upstream server, the web server and the
  client draw on the same buffer pools. In the twin, give the client its own pool, or a
  burst of `/now` requests starves the server's connections. Test 8 concurrent `/now`s
  with a pool of fewer.
- **Stop ordering.** The fixture's destructor cancels and runs until `live_tasks == 0`.
  A handler stuck in a fetch without the stop token holds that for the client's
  `head_timeout` (30 s by default) of virtual time. The twin will pass, slowly, and the
  QEMU test will hit its time limit.
- **DNS in the twin.**
  - The simulated DNS server must answer from the server address DHCP gave, or the
    resolver drops it (RFC 5452 checks in `resolver.hpp`).
  - Test NXDOMAIN (502), no answer (504) and a truncated answer.
  - `sntp-tool/sim.cpp` has a simulated DNS server to copy, or better, to move to a
    testing header first.
- **`sim::legacy`.** `web_serve_test` uses `sim::legacy::stream`, as `http`'s tests do.
  The Streams family is converting streams to throw. If the server or client moves to
  the throwing streams, the twin should use those from the start.

## 6. Scripts and tools

- **A frames-budget writer.** I ran `frames.py list BINARY PATTERN` twice and turned the
  sizes into budgets with an `awk` one-liner (size + 64, rounded up to 64). Then I
  hand-wrote `frames_awaited.json`. Proposal: `frames.py budget SPEC BINARY KEY
  [--write]`. It prints, or writes into SPEC's KEY, a budget for every matching
  coroutine with the rule stated in the spec's `why`. The output is one line per change.
  It would also make a second spec per handler kind cheap.
- **Several binaries in one frames spec.** `frames.py check` reads one binary, so the
  awaited kind needed its own spec file and test. Proposal: `"binaries"` in the spec,
  each budget naming the instantiation pattern it applies to.
- **A standalone build in the inner loop.** `check.py gate` is the only thing that
  builds `build/standalone/<name>`. Proposal: `check.py build -p standalone NAME`, or a
  `--standalone` flag on `check.py test`, about 40 s, to run before the first gate.
- **Mutation filters.** `mutate.py --spec` was right. A dry mode that runs each entry's
  test unmutated and reports whether the filter matches more than one case would catch
  a filter on the wrong test (my survivor). Low value; skip unless it recurs.

## 7. Instructions

- **The agent file:** "Run `tools/lint/source_lint.py` on a new component's first header
  and its first source file". I read it as "new component" and skipped it for a new
  header in an existing component. It should say "every new header and test file".
- **The plan sub-item** said the budget goes "in `libraries/net/http/tests/frames.json`".
  The tool's one-binary design makes that impossible for a new instantiation without
  growing the plain kind's budgets. A worker should not have to rediscover that;
  `frames.py`'s usage could say it.
- **The router self-review's "next worker" notes** said `on_failure` "is already right:
  `current_` is set before the handler runs". It is wrong once handlers suspend.
  `web_coro_test` now covers it; the note misled only briefly.
- **The brief** said "a simulated `http` client fetch". There is no simulated client: it
  is the real `http::client` over simulated streams. Clear enough in practice.

## 8. Recommendations

- [agent] Lint every new header and test file at its first build, not only a new
  component's.
- [script] `frames.py budget SPEC BINARY KEY [--write]`; and multi-binary specs.
- [script] A standalone build of one component in `check.py`, for use before a gate.
- [code] Extract the simulated run loop and stream exchange (in `http`'s
  `http_fixture.hpp` and `web`'s `web_serve_test.cpp`) into a testing header before the
  host twin copies it a third time.
- [code] Move `sntp-tool`'s simulated DNS server into a testing header before hello-web's
  twin needs it.
- [code] Check whether `alloc::arena_ref` is a `frame_allocator_source`. If so, the
  client's coroutines can take the request's arena under GCC too.
- [prompt] For hello-web: the upstream object in state is per-fetch (connect by name,
  then a client), not one long-lived `http::client`.
