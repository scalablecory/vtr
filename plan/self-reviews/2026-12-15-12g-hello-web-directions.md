# Self-review: 12g, the owner's hello-web directions (2026-12-15)

## Header

- Date: 2026-12-15.
- Task: five of the owner's 2026-12-15 directions for hello-web:
  - NTP on `address_changed()`;
  - mDNS logs why it probes again;
  - the event lines name the peer;
  - `/fail` a coroutine with its awaited frames on the page;
  - the screenshots under the measurement lock, and the error pages back in the READMEs.
- Plan items: phase 12g, (b)'s "hello-web shows it", (g)'s retake sub-items, and the
  three direction items.
- Branch: worktree-agent-ab7a46cf9b2a80908. Merge commit f4675967.
- The lead's merge notes: merged clean. Push pending deps. One rerun to file: the 114 older
  hello-web mutation entries `--since main` selected.

## Process

- I would have probed each host's error page before writing item 4.
  - The brief asked that hello_web_twin and hello_web_linux check "fail's coroutine and
    its awaiters" by name. That cannot hold on a hosted build: a coroutine's resume and
    destroy functions have internal linkage, and `hosted_symbols` names through dladdr.
  - I learned it only after rewriting hello.cpp and running hello_web_linux. A
    five-minute probe would have raised the scope question with the lead an hour earlier:
    one `curl /fail` on the Linux process with a coroutine route, plus `nm` on the binary.
  - The QEMU page named everything, from the image's table.
- Before the first gate I would have run every test `check.py list --exact http` names,
  on linux-clang too.
  - I ran the new peer tests on both compilers, but not `http_frames_awaited`.
  - That test failed in the gate: `respond_awaited`'s Clang frame went from at most
    1024 B to 1104 B through the extra `call_handler` layer. The fix, `always_inline`, cost
    a gate rerun of about 10 minutes.
  - The worker brief states this rule ("run every test `tools/check.py list --exact
    <component>` names"); I applied it only to the twins.
- Items 1 to 3 went in order, with the tests and mutation entries written right after
  each unit. That worked: no batch of stale entries at the end.

## Inefficiency

- **The http gate failure:** a full rerun of the http gate, about 10 minutes including the
  standalone build.
- **`check.py gate ...,web-host`** failed at once: web-host is not a component. I had to
  rerun with the four libraries. I had guessed the name instead of running `check.py list
  --exact web-host`, which lists headers, not a component.
- **`mutate.py --since main` on the hello-web spec** selected all 136 entries (about 2.8
  h), because hello.cpp and the web-host headers are in every oracle. I found that only at
  the end, from `--estimate`. Running `--estimate` before each spec run would have shown it
  when the commits were made.
- **The GCC 14 internal compiler error:** about 10 minutes to see that the name `count`
  was the trigger, and then to reduce it. Worth it: the repro is filed.
- **Context:** the session was compacted once, mid item 3. Nothing was lost, since every
  unit was committed or recorded in the plan.

## Rework

- **The twin's long-line case:** I expected a path of 20 characters to fit. With the IPv6
  peer it did not. Cause: I counted the line's width by hand, not from
  `request_line.hpp`'s arithmetic.
- **The long-method case:** I expected a 404. The router answers 501 for an unknown
  method, so the line is at warning. Cause: an unchecked assumption.
- **Invalid mutants:**
  - Event_log `usable` (an unused parameter), item 2. `-Werror` rejected it.
  - Request_log #75, also an unused parameter (`(void)peer`). Same cause.
  - Error_page #131: its `from` occurred twice. I copied the text, but too short.
  - The rules on unused parameters and on a unique `from` were known. I applied them
    after the compile pass, not before.
- **Mismatched tags under Clang** (`struct request` against `class request`) in the new
  forward declaration. I had not checked the definition's keyword.
- **A dropped trailing space:** the Edit tool dropped it in a `replace_all` ("GET /"
  became "GET/"). It needed a second replace.
- **A stale mutation entry:** hello.cpp's `[[gnu::noinline]] fail()` entry went stale
  with the rewrite. `--check-spec` caught it, and the entry was removed.

## The work product

- **`http/peer.hpp`'s dispatch:**
  - It is a compile-time `if constexpr`, so a handler without a peer parameter costs
    nothing: hello_minimal +0.
  - `call_handler` now needs `always_inline` to keep a Clang frame budget. That is fragile:
    any other wrapper on the handler call can repeat the problem.
  - Consider checking, in `frames.json` or a test, that the awaited call site adds no frame
    bytes over the bare call.
- **`request_line.hpp`:**
  - It duplicates the log's escape rule in `escaped_columns` by calling `write_escaped`
    into a counter. Correct, but each line formats its text twice.
  - Measured cost: +5.7 KB in the image. A `log::escaped_width` in log itself would be
    cleaner. Not worth doing now.
- **Item 4 on hosted builds:** the structural check ("at least three awaited frames")
  is weaker than the QEMU check. It is an honest placeholder until frames are named
  (route A or C, filed).
- **The mutation for the await in hello.cpp** is an expected survivor: the await
  demonstrates something, but no page can observe it. A page showing the awaited
  callee would need the full tier.

## Scripts and tools

- **`tools/check.py gate` on a platform directory:** it could say which registered
  components own the files a branch changed under `platforms/web-host`. Better still,
  `gate --changed` could pick the components from `git diff main`. It would have saved the
  web-host attempt.
- **`mutate.py --spec F --since main`:** it could print its estimate first and refuse
  above a limit unless asked (say, the outer tier's 20 minutes). It would have saved
  finding the 2.8 h selection at report time.
- **A page probe:** `tools/probe_page.py ROUTE --hosts linux,sim,uefi` would build the
  example, fetch the route on each host and print the trace lines alone. I fetched the
  page from three logs by hand (grep over the ctest logs, then a QEMU run).
- **`tools/footprint/footprint.py diff`:** worked well (about 10 s per run with ccache).

## Instructions

- The brief for item 4: "hello_web_twin, hello_web_linux (GCC and Clang) and
  hello_web_qemu must check fail's coroutine and its awaiters". It assumed hosted
  names exist. A line in the (b) plan item also assumed it: "`hello_web_twin` and
  `hello_web_linux` ... show `fail()`'s coroutine and its awaiters". A brief that asks for
  a visible result on several hosts could say "probe it on each host first".
- The worker brief's "Before the first gate, run every test `tools/check.py list
  --exact <component>` names" is right. It should say "on linux-gcc and linux-clang":
  the frame budgets are per compiler.
- The `mutate.py` rule "After a code edit, rerun a spec with `--spec F --since main`"
  gives no guard for an example's spec, where one source feeds every oracle. It could
  say: "check `--estimate` first; above the outer budget, split by `--match`".

## Recommendations

- [rule] tests.md, or the worker brief: before the first gate, run the component's every
  test on linux-gcc and linux-clang; frame budgets differ per compiler.
- [script] `mutate.py --since`: print the estimate and refuse above the outer tier's
  budget without `--long`.
- [script] `check.py gate --changed`: gate the registered components a branch changed;
  name the files no component owns.
- [prompt] A brief asking for a visible result on several hosts says "probe it on each
  host first", with the command.
- [code] json's `binder::object`: rename the local `count` (filed; GCC 14 internal
  compiler error).
- [code] Name a coroutine's frames on hosted builds, route A or C (filed).
