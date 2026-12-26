# 0105: Error handlers and the stack trace of a raise

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Amended by: decision 0107 item 7 (2026-12-14, accepted): on Linux the capture is ELF
  interposition (`hal/linux/throw-trace-linux`), not `--wrap` with `-static-libstdc++`;
  item 5's hosted half and the "+225 KB" consequence are superseded. Images keep the wrap.
  Decision 0107 item 6 also supersedes item 5's ring lifetime bound: traces follow
  primary pool slots in images and destructor-managed bounded entries on Linux.
- Amended (2026-12-21, phase 12g (b)): item 1 reaches the streaming kind's failures before
  its head too; they had kept the bare 500.
- Amended (2026-12-25, phase 12q): item 3's page says first what was thrown and while
  handling what, then the calls that led there, the application's with file, line and
  source line; it goes on past one response buffer. Item 4 gets two switches at run time
  (`shown`, `source_lines`) and a page compiled without source lines.
- Date: 2026-12-14
- Phase: 12d
- Governs: `libraries/core/throw-trace/`, `libraries/core/core/`, `libraries/net/http/`,
  `libraries/net/http2/`, `libraries/net/web/`, `platforms/web-host/`, `examples/hello-web/`, `cmake/vtr-app.cmake`,
  `tests/hello-minimal/`, `libraries/net/http3/`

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
  - At `vtr::raise` through a weak function (first chosen, then replaced): `raise` called
    `vtr_failure_raised` only when it was defined. A weak reference pulls no archive
    member, but the test of its address and the call are compiled into every `raise`
    instantiation of every program, traced or not (Evidence): strict pay-for-use broken.
    Only failures thrown through `raise` were traced.
  - An interposed `__cxa_throw` defined in throw-trace's archive: pulled into every
    program that throws and has the archive on its link line (every web program), whether
    it asked or not; on Linux its real counterpart needs `dlsym(RTLD_NEXT)`, an OS API.
  - A weak hook in cxxabi's `__cxa_throw` for images: one test per image, where the wrap
    below costs nothing.
  - The linker's `--wrap=__cxa_throw` in a program that opts in (chosen): every throw is
    traced (a raise, an application's own `throw`, the standard library's), and nothing
    is compiled into `raise` or the runtime. Both the hosted link (lld) and the image link
    (ld.lld-20, without LTO) support it; the Cortex-M and RV32 images link with their GCC
    toolchains, where no image opts in yet (GNU ld has `--wrap` too, untried here).
  - `std::stacktrace`: libstdc++'s needs `-lstdc++exp` and allocates; not in an image.
- **Where a record lives.** In the exception (no: a `vtr::failure` owns nothing and is at
  most 32 bytes, item 9); in thread-local storage (no threads in an image); in a fixed ring
  of four records keyed by the thrown object's address (chosen: no heap, four being the
  exception pool's slots per core). The key was first the failure's kind, code, domain and
  detail, which two raises of the same failure share and a plain throw lacks; the address
  `__cxa_throw` is given is exact.
- **Names on Linux.** dladdr(3) over the dynamic symbol table, the program linked with
  `-rdynamic` (chosen: a few lines, no file reading, and the trace's frames are exported
  functions); reading `/proc/self/exe`'s `.symtab` (complete, but a symbol table parser
  in the host); DWARF (libbacktrace-sized).
- **How a router finds the error handler.** A host option in decision 0104's shape (each
  host needs a part); a template parameter of the table; a state object the router finds
  by concept, as it finds a wall clock (chosen: every host serves it unchanged, the
  application passes it among its state, and a router without one has no member).

## Decision
- **1. The boundary's hook**: http's and http2's handlers of every kind call a handler's
  `void failure_response(const request_head&, const std::exception*, response&) noexcept`,
  when it has one, inside the catch and after `on_failure`, with the response emptied to a
  500; what it writes and sets is the response. A streaming handler's answer is written
  into a response buffer and sent with a Content-Length in place of its stream (the bare
  500 when no buffer is free or the answer forwards a body). Any failure after the head
  keeps item 19's behaviour (a reset).
- **2. The error handler concept**: `web::error_handler<H>` is
  `answer_failure(head, thrown, rs) noexcept`. The router's state objects are searched for
  the first that satisfies it; only then does the router have `failure_response`, which
  calls it. It must not throw, suspend or do I/O, and sees every failure before the head.
  An application supplies its own as a state object (a test's JSON handler).
- **3. The default page**: `web::basic_error_page<Symbols>` writes the standard 500 page:
  HTML unless the request's Accept rates text/plain above text/html or refuses text/html
  (then plain text); the request line, the exception's dynamic type (the eight kinds by
  name), a `vtr::failure`'s code, domain and detail, `what()`, and the trace of its throw,
  each frame named by `Symbols` (a `web::symbol_source`). Every text from the exception or
  the request is HTML-escaped. Lines are cut at a fixed length, so the page fits a 4 KB
  response buffer. Each host names `web::error_page`: hosted_symbols on the Linux and the
  simulated hosts, `no_symbols` (addresses) in an image.
- **4. Opt-in**: an application asks for the page by passing `web::error_page{}` among its
  state; without it the 500 stays bare, what() never reaches a client, and no trace is
  captured. Such an application is built with `vtr_app(... TRACES)`, which links the
  capture (item 5) into each of its builds. Gates: `web_footprint_unused` (a table
  without one links none of the page, `failure_response` or the capture),
  `hello_web_footprint_error_page` (hello_web links them), `hello_web_footprint_no_trace`
  (hello_web_https has no wrap and none of the capture), `core_raise_footprint` (each
  `vtr::raise` instantiation no larger than a copy of its throw, on every preset).
- **5. The capture**: in the runtime's throw, by the linker. `vtr::throw-trace-capture`
  (an INTERFACE target beside `vtr::throw-trace`) adds `-Wl,--wrap=__cxa_throw` and
  `--wrap=__cxa_allocate_exception` to a program that links it, and in a hosted program
  `-static-libstdc++`: libstdc++.so's own throws (`vector::at`'s `out_of_range`) call its
  internal `__cxa_throw`, which a wrap cannot reach, so the opted-in program links the
  library's members instead. In an image cxxabi is static already: the wrap is the whole
  change, and cxxabi has no hook. The wrap is a separate target because web links
  throw-trace (its page calls `find`) into every web program, and a wrap there would pull
  the capture into all of them. `__wrap___cxa_throw` walks the stack with
  `_Unwind_Backtrace` into a ring of `slots` (4) records of `max_frames` (16) return
  addresses, the frame that called `__cxa_throw` first (a raise's own), claimed by a
  32-bit atomic counter and guarded by a sequence (odd while written), so `find` skips a
  record a later throw is overwriting; then it calls `__real___cxa_throw`.
  `__wrap___cxa_allocate_exception` forgets any record of the address it returns (an
  earlier exception, caught and freed, at the same place). `find(e)` takes the newest
  record of e's most derived object (`dynamic_cast<const void*>`). `find` reads
  `__real___cxa_allocate_exception`, so a program that calls it without the wrap fails to
  link (`throw_trace_needs_capture`) instead of finding no trace. (Superseded on Linux by
  decision 0107 item 7: no wrap and no `-static-libstdc++`; the program defines
  `__cxa_throw` and `__cxa_allocate_exception` as the wraps, and `hal/linux/throw-trace-linux`
  defines the `__real___` ends through `dlsym(RTLD_NEXT)`.)
- **6. Rethrow**: `throw;`, `std::rethrow_exception` and a copied `std::exception_ptr`
  raise the same object without `__cxa_throw` (a dependent exception in an image): `find`
  answers the original throw's record, the place the exception was made and first thrown,
  not where it was rethrown (the more useful of the two, and the only one with no second
  capture to pay for). An exception caught and a different object thrown in its place has
  its own record. One made by `std::make_exception_ptr` was never thrown: its allocation
  forgot any record at its address, so it has none, even once rethrown.
- **7. Linux names**: `web_host::hosted_symbols` names a return address with dladdr and
  `__cxa_demangle` (copied into the page's buffer, the demangler's allocation freed). A
  Linux host program that passes the page is linked with exported symbols
  (`vtr_app(... TRACES)`, ENABLE_EXPORTS; a twin that shows names sets it on its
  executable); the others export nothing of their own. (Decision 0107 item 10a puts the
  name table in such a program's file; `hosted_symbols` asks it first, dladdr after.)

## Consequences
- hello-web's `/fail` and `/fail/plain` show the page with a trace on Linux, in the twin
  and on QEMU; hello.cpp stays one screen (43 lines).
- A trace shows the machine stack: from a coroutine resumed by the executor it is the
  resume path, not who awaited whom (part (b) adds the async chain).
- An image's trace is addresses only until part (c) (an embedded symbol table, or the
  build id and an offline tool).
- Decision 0107 item 6 replaces the original four-throw retention bound: records follow
  live exceptions (primary pool slots per core in images; a bounded synchronized table
  released by an exception destructor trampoline on Linux). Hosted exhaustion counts
  a dropped new trace without overwriting a live one. Four exceptions retained across
  eight later throws are checked on Linux and all five no-OS profiles.
- Strict pay-for-use: a program that does not opt in has no wrap, none of the capture, and
  `raise` is its throw alone (Evidence). An opted-in Linux program carried libstdc++'s
  members statically (hello_web: +225 KB of text) until decision 0107 item 7; an opted-in
  image carries the capture alone.
- The opt-in is a link option, not a header choice: an application that passes the page
  must also say `TRACES` (or link `vtr::throw-trace-capture`); forgetting it is a link
  error naming `__real___cxa_allocate_exception`, never a page without traces.
- Revisit if a host's handler needs the trace of a failure after the head, or if a
  program that opts in loads shared libraries (their throws are outside the wrap).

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
  table); now only hello_web (`TRACE_NAMES`, since renamed `TRACES`, 916 exported symbols)
  has it, and hello_web_https exports 4.
- 2026-12-14, the capture moved to `__cxa_throw`: `throw_trace_test` (12 cases: a raise, an
  application's own throw, `vector::at`'s from the standard library, a catch of a base at
  another address, truncation, `throw;` and a copied `exception_ptr` rethrown, a caught
  exception replaced by another, a newer throw caught inside, `make_exception_ptr`,
  overwriting, the counter) on linux-gcc, linux-clang and linux-asan (`--wrap` with
  `-static-libstdc++` under ASan and TSan was tried first in a scratch program: every
  throw wrapped, the sanitizers' own `__cxa_throw` interceptors notwithstanding);
  `throw_trace_needs_capture`; `web_error_test` (10 cases); `hello_web_twin`,
  `hello_web_linux` (`fail_plain()` named in `/fail/plain`'s page) and `hello_web_qemu` on
  kvm-x86_64 (both pages with addresses; 25.8 s).
- 2026-12-14, sizes, `vtr::raise` per instantiation (`core_raise_footprint`'s object, the
  presets' flags), with the hook in `raise` and now: `raise<state_conflict>(errc)` 120 to
  86 bytes on GCC 14 (linux-gcc), 91 to 62 on Clang 20 (kvm-x86_64); the domain form 123
  to 88 and 101 to 64, each equal to its copy without the hook. `llvm-size` text, the
  merge base (hook) against now: hello_web_https, which does not trace, linux-gcc 503,942
  to 502,876 (-1,066; the base also linked throw-trace's ring and `vtr_failure_raised`,
  now absent), kvm-x86_64 `.elf` 700,479 to 698,871 (-1,608); hello_web, which traces,
  linux-gcc 521,727 to 747,061 (+225,334: libstdc++ linked statically), kvm-x86_64
  386,011 to 385,786 (-225).
