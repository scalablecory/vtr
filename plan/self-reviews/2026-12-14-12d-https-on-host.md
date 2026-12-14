# Self-review: 12d, HTTPS for a route table on the host

- Date: 2026-12-14
- Task: decide how an application asks for HTTPS (a config field or a second route
  table), record it, and build it. The web-app's TLS images are to run as a route table
  on the host with no TLS plumbing of their own, and hello-web is to ask for HTTPS the
  same way, shown in a test.
- Plan item: `plan/phase-12d-application-libraries.md`, "The web app rewritten on the
  router and on the UEFI host", the TLS sub-item.
- Branch: `worktree-agent-aff70c6fab0c511c4`, last commit before the merge `83b273f6`.
  Merged into main as `5985a4e2`.
- Lead's merge notes: merged cleanly. decisions (92 records), docs_check, source_lint,
  `ci.sh deps` and compliance passed. The lead made no fixes.

## Process

The order was:
1. Read the brief's list: the sub-items, two self-reviews, `uefi.hpp`, web-app's
   `uefi.cpp`, `https.hpp` and `tls.cmake`, `examples/https`, tls-stream and `web`.
2. Took baseline sizes from a kvm-x86_64 build (123.8 s).
3. Wrote decision 0103.
4. Moved web-app's `https_server` into `platforms/web-host/common`.
5. Added a `run(const https&, ...)` for each host (sim, UEFI, Linux).
6. Converted web-app.
7. Added hello-web's HTTPS build, its twin, its Linux tests and its footprint gates.
8. Wrote the mutation specs, ticked the plan item and merged main.

What I would change:
- **Run `source_lint.py` on the moved headers before the first build, not after the twin
  passed.** The move carried web-app's one-letter names (`i`, `t`, `h`, `d`, `b`, `o`,
  `m`, `s`) into a component whose lint is stricter. The lint caught them after the
  tests were green, so the renames cost a rebuild and a rerun of the twins. The agent
  file already says to run it at the first build. A move counts as a first build, and I
  did not treat it as one.
- **Start the twin test from the counters the router actually increments.** I wrote the
  "one table on both schemes" twin expecting `not_found == 2` from two item lookups.
  The router does not count a handler's own `web::not_found()` as a refusal. The fix was
  a `/nowhere` request on each scheme, which cost one more build and run. Reading
  `router.hpp`'s stats comments first (twelve lines) would have avoided it.
- **Check the include graph of a header I make common before using it.** The new
  `web_host/https.hpp` first included `application.hpp`, which pulls in `fetch.hpp`, and
  that broke the linux-gcc build (see "Rework"). A `tools/probe.py --no-run` compile of
  the new header alone, with `-Wshadow`, would have shown it in seconds.

## Inefficiency

- **A full-tree linux-gcc build, 276 s.** My first `check.py test` list included
  `m1_tls_credentials_*`. Those ctests have no `build-target` label, so `check.py`
  built the whole tree. Naming only labelled tests, or adding the label, would have
  built about 15 targets.
- **`check.py lint --fix --format-only` crashed** when its file list included
  `examples/web-app/linux_tls.hpp`, which I had already deleted with `git rm`. I listed
  the files again without it. It cost one minute.
- **Mutation runs.**
  - The hello-web spec was run with `--since main` to skip the entries already run.
  - Its UEFI entry needed kvm-x86_64. That was one rebuild of `hello_web_https` and a
    24 s QEMU run for each mutant, which was acceptable.
  - The web-app spec's survivor, `signer_or_panic`, was known before the run. It could
    have been written as `expect: survives` from the start, without running it.
- **No time was lost to waiting or polling.** The builds ran in the background, and I
  acted on their completion notices.

## Rework

1. **The `fetch.hpp` `-Wshadow` failure on linux-gcc.**
   - What happened: `web_host/https.hpp` included `application.hpp` for
     `max_connections`. That header pulls in `vtr/web/fetch.hpp`.
   - The latent issue: in namespace `vtr::web`, `bind.hpp:47` declares
     `using arena = alloc::arena_handle;`. `fetch.hpp`'s `fetcher` names four parameters
     `arena`, at lines 103 (`get`), 140 (`host_field`), 167 (`exchange`) and 192
     (`request`). GCC's `-Wshadow` reports each parameter as shadowing the type, but
     only in a translation unit that includes `bind.hpp` before `fetch.hpp`. Web-app's
     TLS targets were the first such units to build with `-Werror`.
   - My fix: `max_connections` moved to a new `web_host/limits.hpp`, and `https.hpp`
     includes only that. This avoided editing `libraries/net/web`, which another worker
     owned.
   - The fix the `web` library still needs: rename the four parameters and their uses in
     those bodies to `into` (the arena a get copies into), and change the comment at
     line 99 to match. The parameter names its role, not its type.
     - Its test: one translation unit that includes `<vtr/web/bind.hpp>` then
       `<vtr/web/fetch.hpp>`, compiled under linux-gcc. `web`'s existing tests
       may already be such a unit; if not, a scratch probe shows it. Today the order
       of includes in the current tests hides the warning.
   - Cause: a name clash that depends on include order, which no check covers.
2. **`load_tls` compared an `std::optional` with an `std::expected`.** `from_private`
   returns `expected`, and the moved code had assumed `optional`. Cause: I did not
   reread the signer's header after the move, against "Read before calling".
3. **`web_app::listener_reserve` was missing in `sim/https.cpp`.** I added an alias.
   Cause: I grepped for the names I moved, but only in the files I had opened.
4. **The twin's `not_found` count.** Covered under "Process".
5. **The lint renames.** Covered under "Process".

The lead's merge needed no fixes.

## The work product

### The API

- **What landed:** `web::run<Api>(web::https{.credentials = ...}, state...)`. It is a
  single overload, and it is chosen by the type of its first argument.
- **What works:**
  - An application that does not include `<vtr/web/https.hpp>` cannot reach TLS. The
    footprint gate shows that `hello_web` and `web_app_uefi` have the same `.text`
    (293,862 and 314,998) before and after.
  - The credentials type has no default constructor.
- **The overload trap.** Each host's plain `run` takes `State&&...`, a pack of
  forwarding references. Given `run<Api>(https{...})`, the plain `run` binds the
  temporary by `https&&`. That is an exact match, so it beats `const https&` in overload
  resolution. The program then compiles and serves `https` as a piece of state over plain
  HTTP. The fix is a `requires(!(std::is_same_v<std::remove_cvref_t<State>, https> ||
  ...))` clause on each plain `run`, which is three copies.
  - **A rule, not a lint.** clang-tidy's `bugprone-forwarding-reference-overload` covers
    only constructors. A general lint would need to compare overload sets, which is
    not worth writing for one family of functions.
  - **What scales:** a `web::host_option` concept, satisfied by `https` and later
    `mdns` and the test services, in one header. A single constrained plain `run` would
    then exclude every option, so adding an option does not mean editing three hosts.
  - **A cheap per-host check:** a compile test,
    `static_assert(std::is_same_v<decltype(run<Api>(std::declval<https>())), ...>)`, or
    better, a twin that asserts the handshake counter. The sim's mutation entry is
    killed by the twin today, but the UEFI and Linux constraints are proven only by
    their end-to-end tests.
  - **The rule** belongs in `.claude/rules/code.md` or `headers.md`: "an overload set
    that pairs a `T&&...` pack with an overload on a specific type constrains the pack
    to exclude that type; prove the choice with a test". This is the case the rule
    should name.
  - Worth doing now: the rule text. The `host_option` concept belongs with the
    mDNS/test-services item, where a second option arrives.

### The file layout

- **`web_host/https.hpp` and `detail/https_server.hpp`** hold the declarations and the
  bodies. Both are inside the size limits.
- **The three `run_https.hpp` files** are short.
- **The Linux host's `run`** is now a wrapper over `run_with<Api>(server, state...)`. It
  reads more simply than before.

### The tests

- **hello-web's HTTPS build** includes `hello.cpp` with `app_main` renamed by a
  `#define`. It shows that the 33 lines are unchanged, but it is a trick. If hello-web
  grows, a shared `hello_api.hpp` would be cleaner. Not worth doing at 33 lines.
- **Size of the change:** the twin has four cases, there are two new Linux netns tests
  (under 1 s each), and the QEMU run takes 24 s.

### HTTP/2 over the host's HTTPS

Not done; it is an unticked gap.

- **Where HTTP/2 over TLS lives today:** only in `examples/https`. `https_app.hpp`'s
  `serve_one` takes an `H2*` defaulting to `no_h2`, and on ALPN "h2" it calls
  `(*h2)(legacy_handle(st), timers, ctx.g, stop)`. `https_h2.hpp` (102 lines) holds the
  connection's buffer counts and the HTTP/2 settings. The web-app and hello-web images
  never offered "h2", so nothing regressed.
- **Its size is not measured.** `libraries/net/http2/README.md` records no footprint,
  only a benchmark marked "not yet measured".
  - The bss cost can be computed from the example's pools. Each slot takes
    `h2_conn_buffers(slots)` = slots × (2 + `h2_request_buffers`) = 4 buffers of
    32 KiB.
  - At the host's 24 TLS slots, that is 3 MiB of bss, plus `h2_resp_pool`'s
    128 × 4 KiB = 512 KiB.
  - The `.text` of `http2` and HPACK has to be measured: build `https` and `https_h2`
    on kvm-x86_64 and compare `footprint.py report`'s `.text`.
- **Should the ALPN code move to the host? Yes, but as an option, never by default.**
  - Take `web::https{.credentials, .port, .h2 = ...}`. The field's type would be one
    the application passes only if it wants HTTP/2, such as `web::http2_options`. Its
    default is an empty tag, so the server's `if constexpr` drops it.
  - Before it moves, one question needs answering: can the router's handler type be
    served by `http2::serve_connection`? Today that function takes the example's
    handler, not a route table's dispatch.
  - That check is half a day's reading. The move is M-sized: the 102 lines of
    `https_h2.hpp` and the ALPN branch.
  - It would also retire `examples/https`'s mirrored slots (another unticked gap).

### The mDNS and test-services sub-item: what it needs from the host now

- **Today**, web-app's UEFI images are still a hand-written service set. It holds mDNS,
  discard, chargen and bulk, and serves HTTP and HTTPS through the host's
  `https_server`.
- **Making those optional host services needs four things:**
  - **Options compose.** `run` takes one `https` today. It must accept any set of
    options (`https`, `mdns`, `test_services`), in any order, each by its own type.
    This is where the `host_option` concept comes in. Without it, each new option adds a
    term to three `requires` clauses and doubles the overloads.
  - **Stack limits are summed from the options.** `https_route_services` hard-codes
    `stack_limits` with 48 TCP connections: 32 in the budget plus listeners and
    headroom. Each option should declare its sockets (mDNS one UDP socket; discard,
    chargen and bulk their listeners and connections), and the service set should sum
    them at compile time. Otherwise mDNS would fail to bind under TLS, which the host
    turns into a panic.
  - **One connection budget.** The test services' TCP connections must either share the
    `connection_budget` or have a reserve of their own. Today the budget covers only the
    HTTP and HTTPS listeners (`listener_reserve` = 8 each).
  - **mDNS's name matches the certificate.** The test leaf is for `vtr.local`, and the
    hello-web HTTPS tests use Host and SNI `vtr.local`. An `mdns` option should take the
    name, and with `https` the host could check that the leaf covers `<name>.local`,
    the same way `key_matches_leaf` checks the key.
- **The NIC guidance from the Intel NICs review applies.** A new service hook is detected
  with `requires` and passed through `service_hooks`, and segmentation stays behind
  `if constexpr`.
- **Pay-for-use:** each option needs a footprint gate shaped like
  `hello_web_footprint_no_tls`, which forbids `mdns` and `discard`, `chargen` and
  `bulk` symbols when the option is absent.

### The decision record

0103 states the five points, the alternatives and the consequences. It does not settle
how options compose when a second one arrives. The `host_option` concept belongs in
0103's consequences or in the mDNS item's own record.

## Scripts and tools

- **`check.py test` gave no warning before a full-tree build.** When a test lacks a
  `build-target` label, it builds everything. It should print the unlabelled tests and
  ask for `--all`.
  - Proposal: `check.py test` refuses an unlabelled test unless `--whole-tree` is given,
    and names the tests.
  - It would have saved 276 s once, and it will recur for anyone who names
    `m1_tls_credentials_*`.
- **`check.py lint --fix --format-only` crashed on a deleted path.** It should skip a
  path that `git ls-files` no longer lists, and say so.
- **I ran footprint comparisons by hand.** I ran `footprint.py report` on four images
  before and after, then lined up the numbers myself.
  - Proposal: `footprint.py diff --before DIR --after DIR IMAGE...`. Each run would be
    saved to a JSON file in the scratchpad, and the diff would print one line per image
    with `.text` and `.bss` and their deltas.
  - It would have saved two manual passes, and it would make "sizes before and after",
    which briefs ask for, one command.
- **The include-order shadow.** A probe that compiles every public header of a component
  after every other one with `-Wshadow -Werror` would find the `fetch.hpp` clash. Call it
  `tools/probe.py --header-pairs COMPONENT`. Pairs are quadratic in the number of
  headers, but `web` has about 20, so that is 400 small compiles. Run all headers in one
  translation unit, in two orders (sorted and reverse-sorted), and that covers most
  cases at a cost of 2 compiles.

## Instructions

- **The brief said "HTTP/2 over TLS (ALPN h2) keeps working where it does today".** That
  was right, but I had to find out myself where it works today: only `examples/https`.
  One line in the brief ("only `examples/https` offers h2; web-app does not") would have
  saved some reading.
- **The brief said "Show it in a test, not by changing hello-web's 33 lines".** It left
  the mechanism open, and the `#define` trick is the result. It is acceptable, but a
  brief that expects a shared header could say so.
- **The agent file says "Run `tools/lint/source_lint.py` on every new header, source
  and test file at its first build".** It does not mention moved files. Code moved into
  a component with a stricter lint is new to that component's lint. The line should
  read "every new or moved header, source and test file".
- **The lead's mid-task NIC guidance was precise and cheap to follow.** I did not have to
  touch `uefi.hpp`, so the `uefi_run.hpp` split did not come up.

## Recommendations

- [code: `web`] Rename `fetch.hpp`'s four `arena` parameters (lines 103, 140, 167, 192)
  to `into`, and add a test translation unit that includes `bind.hpp` before `fetch.hpp`
  under linux-gcc.
- [rule: `.claude/rules/headers.md` or `code.md`] An overload set that pairs a `T&&...`
  pack with an overload on a specific type constrains the pack to exclude that type, and
  a test proves which one is chosen.
- [code: `platforms/web-host`] Add a `web::host_option` concept and one constrained plain
  `run` for each host, when the mDNS/test-services item adds the second option. Stack
  limits should be summed from the options.
- [plan: 12d] HTTP/2 on the host's HTTPS: first, check that `http2::serve_connection` can
  dispatch to a route table; then add a `.h2` option on `web::https` (an empty tag by
  default) and measure `https` against `https_h2` `.text` on kvm-x86_64.
- [script] `check.py test` refuses unlabelled tests without `--whole-tree`.
  `lint --format-only` skips deleted paths. Add `footprint.py diff`.
- [agent] In "Run `source_lint.py` on every new header...", add "or moved".
- [prompt] A brief that requires a feature to "keep working where it does today" names
  where that is.
