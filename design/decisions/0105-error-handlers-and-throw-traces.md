# 0105: Error handlers and the stack trace of a raise

- Status: proposed
- Date: 2026-12-14
- Phase: 12d
- Governs: `libraries/core/throw-trace/`, `libraries/core/core/`, `libraries/net/http/`,
  `libraries/net/web/`, `platforms/web-host/`, `examples/hello-web/`, `cmake/vtr-app.cmake`

## Context
Decision 0096 item 19 made the HTTP server's handler boundary answer a handler's throw
with a bare 500 and call the handler's `on_failure`. The owner asked (2026-12-14) for
hello-web to show what that boundary does: a route that throws, answered with a standard
500 page showing the exception and a real stack trace, captured where it was thrown. The
page is made by a customizable error handler; detail and tracing are opt-in and off by
default (a page with internals must not reach every client; a capture costs every throw).

The throw site's frames are gone by the time a catch runs, so the trace has to be taken
before the throw. In a hosted build the throw is the toolchain's `__cxa_throw`; in an image
it is `libraries/core/cxxabi`'s. Both unwinders (libgcc's, `libraries/core/unwind`'s)
offer the Itanium ABI's `_Unwind_Backtrace`.

This record settles part (a) of the item: the error handler concept and a trace on Linux
named by function. Part (b) (the `co_await` chain as async frames) and part (c) (names in
an image) are open in the plan and add their items here.

## Alternatives
- **Where the trace is taken.**
  - Wrap `__cxa_throw` (`--wrap` on Linux, a hook in cxxabi in an image): every throw is
    traced, the application's own `throw` too. On Linux it needs a link option per
    program that opts in, and an interposed `__cxa_throw` in a static archive is pulled
    into every program that throws, whether it asked or not; in an image a hook in the
    runtime is a pointer every image carries.
  - At `vtr::raise` through a weak function (chosen): `raise` calls
    `vtr_failure_raised` only when it is defined. A weak reference pulls no archive
    member, so only a program that links throw-trace's capture (by calling `find`) has
    one. The cost to every other program is `raise`'s test of a null address, on a path
    that already throws. Only failures thrown through `raise` are traced: library code
    throws through nothing else (decision 0096 item 11); an application's own `throw` has
    no trace.
  - `std::stacktrace`: libstdc++'s needs `-lstdc++exp` and allocates; not in an image.
- **Where a record lives.** In the exception (no: a `vtr::failure` owns nothing and is at
  most 32 bytes, item 9); in thread-local storage (no threads in an image); in a fixed ring
  of four records keyed by the failure's kind, code, domain and detail (chosen: no heap, four
  being the exception pool's slots per core).
- **Names on Linux.** dladdr(3) over the dynamic symbol table, the program linked with
  `-rdynamic` (chosen: a few lines, no file reading, and the trace's frames are exported
  functions); reading `/proc/self/exe`'s `.symtab` (complete, but a symbol table parser
  in the host); DWARF (libbacktrace-sized).
- **How a router finds the error handler.** A host option in decision 0104's shape (each
  host needs a part); a template parameter of the table; a state object the router finds
  by concept, as it finds a wall clock (chosen: every host serves it unchanged, the
  application passes it among its state, and a router without one has no member).

## Decision
- **1. The boundary's hook**: http's buffered and awaited kinds call a handler's
  `void failure_response(const request_head&, const std::exception*, response&) noexcept`,
  when it has one, inside the catch and after `on_failure`, with the response emptied to a
  500; what it writes and sets is the response. A streaming handler's failures and any
  failure after the head keep item 19's behaviour.
- **2. The error handler concept**: `web::error_handler<H>` is
  `answer_failure(head, thrown, rs) noexcept`. The router's state objects are searched for
  the first that satisfies it; only then does the router have `failure_response`, which
  calls it. It must not throw, suspend or do I/O, and sees every failure before the head.
  An application supplies its own as a state object (a test's JSON handler).
- **3. The default page**: `web::basic_error_page<Symbols>` writes the standard 500 page:
  HTML unless the request's Accept rates text/plain above text/html or refuses text/html
  (then plain text); the request line, the exception's dynamic type (the eight kinds by
  name), a `vtr::failure`'s code, domain and detail, `what()`, and the trace of its raise,
  each frame named by `Symbols` (a `web::symbol_source`). Every text from the exception or
  the request is HTML-escaped. Lines are cut at a fixed length, so the page fits a 4 KB
  response buffer. Each host names `web::error_page`: hosted_symbols on the Linux and the
  simulated hosts, `no_symbols` (addresses) in an image.
- **4. Opt-in**: an application asks for the page by passing `web::error_page{}` among its
  state; without it the 500 stays bare, what() never reaches a client, and no trace is
  captured. Gates: `web_footprint_unused` (a table without one links none of the page,
  `failure_response` or the capture), `hello_web_footprint_error_page` (hello_web links
  them).
- **5. The capture**: throw-trace defines core's weak `vtr_failure_raised`; it walks the
  stack with `_Unwind_Backtrace` into a ring of `slots` (4) records of `max_frames` (16)
  return addresses, `raise`'s own frame first, claimed by a 32-bit atomic counter and
  guarded by a sequence (odd while written), so `find` skips a record a later raise is
  overwriting. `find(e)` takes the newest record whose kind, code, domain and detail are
  e's.
- **6. Linux names**: `web_host::hosted_symbols` names a return address with dladdr and
  `__cxa_demangle` (copied into the page's buffer, the demangler's allocation freed). A
  Linux host program that passes the page is linked with exported symbols
  (`vtr_app(... TRACE_NAMES)`, ENABLE_EXPORTS; a twin that shows names sets it on its
  executable); the others export nothing of their own.

## Consequences
- hello-web's `/fail` shows the page on Linux, in the twin and on QEMU; hello.cpp stays
  one screen (43 lines).
- A trace shows the machine stack: from a coroutine resumed by the executor it is the
  resume path, not who awaited whom (part (b) adds the async chain).
- An image's trace is addresses only until part (c) (an embedded symbol table, or the
  build id and an offline tool).
- Two raises of the same kind and code between a throw and its catch (a raise caught
  inside the handler, then the same raised again) make `find` answer the newer, which is
  the one that escaped. A record older than four raises is gone.
- Not strict pay-for-use: the hook in `raise` is code in every program, traced or not
  (Evidence: about 30 to 40 bytes per instantiation, 1 to 1.6 KB in hello_web_https). No
  link-time choice removes it: the test (or, with a strong no-op default in core that
  throw-trace replaces, an unconditional call) is compiled into each instantiation before
  the link; a build-selected macro would give one inline template two bodies across
  separately built libraries (an ODR violation). What would make it zero: the capture in
  the throw path instead of in `raise`, recording the thrown object's address in
  `__cxa_throw` (`-Wl,--wrap=__cxa_throw` linked only into a program that opts in on
  Linux; one weak test in cxxabi's `__cxa_throw` per image), with `find` matching by
  address, which also traces throws that bypass `raise`. Open in the plan (12d), for the
  owner to weigh against the 1 to 1.6 KB.
- Revisit if applications throw their own types often enough to want a `__cxa_throw`
  hook, or if a host's handler needs the trace of a failure after the head.

## Evidence
- 2026-12-14: `throw_trace_test` (8 cases: the frames of a raise through named functions,
  a domain, truncation at 16, the newest of two, a newer one of another code skipped,
  overwriting, a plain throw), linux-gcc and linux-clang; `web_error_test` (9 cases), `http_failure_test`'s failure_response case;
  `hello_web_twin` and `hello_web_linux` name `vtr::raise<vtr::state_conflict>(vtr::errc)`
  and `fail()` in the page; `hello_web_qemu` on kvm-x86_64 shows the page with addresses.
- 2026-12-14, the hook's cost in a program that does not trace (hello_web_https, which
  links no throw-trace; 11 `raise` instantiations), `raise` without the hook against with
  it, `llvm-size` text: linux-gcc 502,392 to 503,454 bytes (+1,062; data +24);
  kvm-x86_64 `hello_web_https.elf` 697,883 to 699,471 (+1,588; data +8). Per
  instantiation (a probe TU, the presets' flags): `raise<state_conflict>(errc)` 86 to 120
  bytes on GCC 14, 62 to 91 on Clang 20 (kvm-x86_64); the domain form 88 to 123, 64 to 101.
- 2026-12-14, exported symbols: with ENABLE_EXPORTS on every Linux app (as first merged)
  hello_web_https's text was 1,443,328 bytes against 502,392 without (its dynamic symbol
  table); now only hello_web (`TRACE_NAMES`, 916 exported symbols) has it, and
  hello_web_https exports 4.
