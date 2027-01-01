# 0096: Exceptions and RTTI in every build, and the error conventions

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-13
- Phase: 13j
- Supersedes: [0004](0004-error-handling.md).
- Amends: [0011](0011-native-io-api-shape.md) (a completion's status holds only the
  value-class codes of item 4).
- Governs: `CMakeLists.txt`, `cmake/`, `examples/https/`, `examples/storage-demo/`,
  `examples/web-app/`, `hal/`, `libraries/`, `platforms/`, `tests/`, `tools/`

## Context

Decision 0004 made every library build `-fno-exceptions -fno-rtti` and report every
failure as a `std::expected`. The owner reversed that (2026-12-13; `plan/rules.md`, "C++
exceptions and RTTI"): vtr is designed around exceptions, with RTTI, in every build
(hosted, no-OS and simulated), used appropriately. It is not an opt-in mode. The design
choices are Claude's.

Phase 13j ([plan/phase-13j-exceptions.md](../../plan/phase-13j-exceptions.md)) numbers
eight decisions; this record makes them binding (items 1 to 8) and adds the API
conventions every library and 12d's `web` are written to (items 9 to 22). Three research
notes stand behind it:

- [research/cxx-exceptions-hot-paths.md](../../research/cxx-exceptions-hot-paths.md):
  exceptions shrink deep synchronous chains (HPACK's decoder 16 to 22% smaller on
  64-bit, a six-deep chain about half), gain nothing in flat parsers, cost one rethrow
  per coroutine frame (code +53 to +183%), and make each failure 3 to 60 times dearer
  than a returned value. A bad TCP segment costs 911 instructions as a value and 15,420
  as a throw on x86-64 (1,683 and 44,714 on RV32).
- [research/cxx-exceptions-rtti-noos.md](../../research/cxx-exceptions-rtti-noos.md):
  what a no-OS runtime needs, and that a throw through a frame built without exceptions
  either terminates or silently skips that frame's destructors.
- [research/exceptions-api-conventions.md](../../research/exceptions-api-conventions.md):
  every error site in 99 components classified, the conventions drafted, three real APIs
  rewritten, the contract-suite changes, the rule drafts and 16 risks (R1 to R16).

Two notes assumed an opt-in mode and coroutines as a conversion boundary; the owner's
direction replaced both (items 1 and 5).

## Alternatives

- **Keep 0004 (values everywhere).** Refused by the owner's direction.
- **Opt-in per composition (`VTR_EXCEPTIONS`), one mode per image**, the hot-path note's
  design: pay-for-use when off, but two builds of every library, COMDAT mixing hazards,
  and APIs that must offer both forms. Refused: the owner's direction is "not an opt-in
  mode".
- **Exceptions everywhere, coroutines as a conversion boundary** (`task<T>` turns a throw
  into an `expected`): saves the per-frame rethrow but keeps two error mechanisms in
  every coroutine API, which is most of vtr's I/O. Refused (item 5); a measured hot path
  is flattened instead.
- **Throw for everything, line-rate input included:** lets a peer choose how often vtr
  pays 6 to 60 times the cost of a value; a sender on a tenth of a 100 Mb/s link
  saturates a Cortex-M33. Refused (item 4).
- **The toolchain's runtime on no-OS** (libgcc_eh, libsupc++, or LLVM's libunwind and
  libcxxabi): needs a heap, TLS, a static initialiser and `_dl_find_object` shims, and
  breaks the from-scratch rule for runtime code. Refused (item 2).
- **A closed set of exception types with no RTTI**: smaller catch matching, but refuses
  `std::exception`, catch by base and third-party C++. Refused (item 3).

## Decision

The phase's decisions:

- **1. Exceptions are on everywhere.** Every target compiles with exceptions once the
  in-tree runtime works on every no-OS target: `-fno-exceptions` leaves `vtr_profile` in
  phase 13j's E6, with `-fno-rtti` (item 3). Hosted builds use the toolchain's runtime;
  no-OS images use the in-tree one (item 2). Every frame in an image is built with
  exceptions and has an unwind entry, except the interrupt and entry stubs that must not
  be unwound through (E2's post-link check lists them). The footprint gates are
  re-baselined with the tables counted, and the M1 images' sizes before and after are
  recorded (E6).
- **2. The no-OS runtime is in-tree.** Two portable components, created by E3 and E4 and added to
  this record's Governs line in their first commit:
  libraries/core/unwind/ (the language-independent level: a DWARF CFI unwinder for
  x86-64, AArch64 and RV32, `.eh_frame_hdr` binary search through linker symbols,
  two-phase raise and resume, and in E5 the EHABI unwinder and
  `__aeabi_unwind_cpp_pr0/1/2` for Cortex-M) and libraries/core/cxxabi/ (the
  personality routine and LSDA parser, the `__cxa_*` layer, the type-info classes of
  item 3, the per-core exception pool and caught stack, and libstdc++'s
  `std::__throw_*` helpers, R8). The register save and restore each unwinder needs is
  assembly, so it lives in each architecture's `hal/` component (`hal/x86_64/`,
  `hal/aarch64/`, `hal/riscv/`, `hal/cortex_m/`) behind one function pair the unwinder
  declares. Exception objects come from a fixed per-core pool of four slots (R12),
  independent of 13i's heap, so a throw never allocates and `std::bad_alloc` can always
  be thrown; exhaustion of that pool is a panic. The caught-exceptions stack is per
  core, indexed by the core number the executors keep (decision 0037); the runtime uses
  no TLS, because a handler cannot `co_await` and a throw in progress cannot suspend.
  The unwinder has no mutable state; `exception_ptr` counts references without atomics
  and never crosses a core (R6).
- **3. RTTI is on everywhere.** The in-tree runtime implements the `__cxxabiv1`
  type-info classes (`__class_type_info`, `__si_class_type_info`,
  `__vmi_class_type_info`, the fundamental and pointer type-infos), `__dynamic_cast`
  (virtual and ambiguous bases included), `typeid` and `std::type_info` comparison, and
  the personality routine matches handlers through them, as the platform ABI does
  (E4b). Any type may be thrown and caught. `dynamic_cast` is allowed where a design
  needs it (a hierarchy that is open to the application); it is not a substitute for
  static composition on a hot path (CLAUDE.md, "Strict pay-for-use").
- **4. What throws and what stays a value.** Applied as an ordered test, the first that
  holds decides (the research's section 1):
  1. A bug in the program (a broken invariant, a sizing error the tests find):
     **panic**, as today.
  2. An outcome the caller's normal control flow handles (would-block, end of stream,
     an incomplete parse, a lookup that found nothing, a refused optional request, a
     predicate's "no", one exchange of a retrying loop that got no answer): **value**.
  3. Input a peer can send at line rate (per packet, request, stream or sample),
     rejected by a parser whose caller counts and drops (a bad checksum or frame, a
     malformed datagram, an HTTP 400): **value**. Otherwise a peer chooses how often vtr
     pays for a throw. An ICMP-derived error on a datagram socket is in this class: an
     off-path sender can forge it.
  4. Exhaustion the caller can wait out or retry (a pool, ring or queue): **value**
     (`plan/rules.md`, "Resource policies"; CLAUDE.md, "Failures are not timeouts").
     Exhaustion the caller cannot sensibly continue from (a full volume, a table that
     must hold what was loaded) throws `out_of_space`.
  5. Cancellation: **value** (item 5).
  6. Otherwise the operation could not do what it promised: **throw** one of item 10's
     kinds. This includes I/O failure, a reset or timed-out connection's stream, a TLS,
     HTTP/2 or QUIC connection error, malformed stored, firmware or device input, and an
     operation a retrying loop gave up on (a resolver that asked every server throws
     `connection_failure`).

  Two readings settled in the phase (R3, R10): a refused accept and a per-stream reset
  stay values; misuse that returns an error today (a write after shutdown, a second
  handshake) throws `state_conflict` or `invalid_argument` and does not become a panic
  during E9. A new panic needs its own review.
- **5. Exceptions propagate through coroutines.** `task<T>`'s `unhandled_exception()`
  stores `std::current_exception()`, and its awaiter's `await_resume` rethrows it (E7).
  Cancellation is a value (`canceled` in the operation's `io::completion` or
  `io::outcome`), never thrown: its awaiter must see it to reclaim the buffer. The cost
  (one rethrow per frame, the per-frame handler, an `exception_ptr` in every promise,
  R7) is measured on the M1 compositions and recorded; where a measured hot coroutine
  path grows past its footprint or benchmark budget, that path is flattened, and
  propagation stays.
- **6. `noexcept` boundaries.** Interrupt handlers, completion and timer callbacks, the
  executor loop and everything an ISR calls are `noexcept`, checked by
  `static_assert(std::is_nothrow_invocable_v<...>)` in the concepts that accept them
  (13h's D23). An exception escaping a detached task is a panic naming the task. The
  interrupt entry stubs (assembly, and the trap frame they build) have no unwind entry;
  an unwind that reaches one finds none and terminates, and `std::terminate` is the
  platform panic. The C++ handlers they call keep their tables (E2), so a panic's
  backtrace reaches the stub; E2's post-link check lists the stubs
  (`tools/footprint/unwind_exempt.json`).
- **7. The freestanding rule changes** from "no exceptions, RTTI" to "exceptions and
  RTTI through the in-tree runtime". The text changes now, in this record's commit, in
  `CLAUDE.md`, `plan/rules.md`, `.claude/rules/code.md`, the `new-library` skill,
  `design/requirements.md` (REQ-S5) and `ARCHITECTURE.md`; what the tree enforces
  changes with the items that build it (item 22). `freestanding_link_probe` changes in
  E6, when there is a runtime for it to link: it links the in-tree runtime on the five
  no-OS presets and throws and catches through it.
- **8. Fuzz targets** treat an exception escaping the target's documented entry, or of
  a type the entry does not document, as a crash: the target catches exactly the kinds
  its entry documents. Executions per second before and after the conversion are
  recorded for every parser, and a parser whose rate falls by more than half is reviewed
  against item 4 (it may be a line-rate parser that should not throw, R14).

The conventions:

- **9. One root, eight kinds.** `vtr/core/failure.hpp` in `libraries/core/core/` holds
  `vtr::errc` (the code enum, `io::error`'s values plus `malformed`,
  `protocol_violation`, `authentication`, `not_found`, `exists`, `not_empty`,
  `read_only`, `no_space`, `out_of_range`), `vtr::error_domain`, the root
  `vtr::failure` (derived from `std::exception`: `code()`, `domain()`, `detail()`,
  `is(e)`, and `what()`, which returns a static string) and its kinds. `async-io` keeps
  `namespace vtr::io { using error = vtr::errc; }` (R1), so libraries that do not depend
  on `async-io` (media, `devicetree`, `x509`) can throw. A vtr exception is
  nothrow-copy-constructible, at most 32 bytes, and owns nothing: no lease, no string,
  no pointer into a frame or an arena (a polymorphic class is never trivially copyable,
  so the rule is stated this way; probe in Evidence). The type lands in E8, the first
  item whose code throws it.
- **10. The kinds**, all `final`, by what failed and not by library: `io_failure`
  (device, firmware, kernel), `connection_failure` (reset, refused, aborted, timed out,
  unreachable), `protocol_failure` (the peer broke the protocol; detail: the wire
  code), `malformed_data` (stored, firmware or device input is corrupt),
  `authentication_failure` (signature, MAC, chain, name), `state_conflict` (exists, not
  empty, read-only, closed, not connected, busy), `invalid_argument` (an argument or
  configuration refused; unsupported), `out_of_space` (a bound the caller cannot wait
  out). A library never derives its own exception: it adds an `error_domain` and its
  `enum class error` as the detail, with the mapping from each value to one `errc` and
  one kind kept beside the enum and tested. A handler matches a library's code with
  `catch (const vtr::state_conflict& e) { if (e.is(fat::error::exists)) ... }`.
- **11. Thrown through one helper.** Library code throws only through
  `vtr::raise<Kind>(e)` (an out-of-line `[[noreturn, gnu::cold]]` function whose
  `static_assert` holds item 9's shape) and rethrows only with `throw;` at a conversion
  boundary (item 17). A bare `throw` is for tests. Besides vtr's kinds, library code
  lets through only `std::bad_alloc` (13i's `operator new`, and a standard allocator
  over a per-request arena) and its callees' and callbacks' exceptions. Standard-library
  throws are kept out: no `.value()` on `std::expected` or `std::optional` in library
  code (use `*` after the check; a lint rule in E4, R8).
- **12. One signature per operation.** Its return type carries only the outcomes that
  are values for it (item 4); every failure is thrown. The plain name throws (`open`,
  `read`, `handshake`); there is no `_or_throw` form and no second, non-throwing form of
  one operation. `try_` keeps its one meaning, the non-blocking form whose "no" is
  exhaustion (`try_acquire`, `try_transmit`); it never means "the form that returns the
  error". Outcomes are `std::optional<T>` (one outcome), an outcome enum, `bool` for a
  cancelable wait that otherwise completes (`[[nodiscard]]`), `std::expected<T, O>`
  where `O` holds only outcomes, or `io::completion<T>` for a buffer-owning I/O
  operation. A function whose purpose is to find (`stat`, `next`, `find`, a devicetree
  lookup) returns `std::optional`; one whose purpose is to act on its target (`open`,
  `remove`) throws `state_conflict` (`not_found`) (R9). `io::result<T>` is renamed
  `io::outcome<T>` as each library converts in E9, so a remaining `io::result` is a site
  not yet converted (R2); a debug assertion in the awaiters checks a code's class.
  Amended by [0261](0261-each-layer-knows-its-user.md) item 7: a finished form may have
  two overloads that differ in the cancel token alone. The one with a token returns
  `std::optional<T>`, empty when it was stopped; the one without returns `T`, since it
  cannot be stopped and its caller would have nothing to check. Both throw alike.
- **13. The `Throws:` line.** A public function that can throw ends its comment with
  `Throws:`, kind by kind, each with its codes and condition, then the values it returns
  instead: "Throws: `state_conflict` (`exists`) when `exclusive` and the path exists;
  `out_of_space` (`no_space`); `io_failure` from the device. A missing path is
  `std::nullopt`." A function that passes its callee's exceptions through says so by
  name ("and what `D::read_blocks` throws"); a template over an I/O concept says "and
  what the stream throws". A `noexcept` function has no `Throws:` line.
- **14. The README's `### Errors`.** Under "Ownership, cancellation, allocation" (a
  driver's "Ownership, interrupts, allocation"; the heading is unchanged), a `###
  Errors` subsection states, per public operation that can throw: the kinds it throws
  and the values it returns instead; its guarantee after a throw, one of **strong** (the
  object and the medium as before the call), **basic** (the object valid and usable,
  its contents as stated) or **broken** (every later call throws `state_conflict`
  (`closed`); only `close()` and destruction are allowed); the effects already outside
  the object (bytes sent, blocks written, an alert queued); that a lease held by the
  operation goes back to its pool during unwinding and a borrowed span is not touched
  after the throw; what the destructor does instead of I/O (a destructor never awaits
  or throws: after a throw a connection is closed abortively, with no `close_notify`
  and a TCP RST, and the README says so). It names the inputs that stay values and why
  ("a peer chooses how often"), and the library's conversion boundaries (item 17).
- **15. `noexcept`.** Required: item 6's boundaries, destructors, move constructors and
  move assignments, `swap`, `close()`, an awaiter's `await_ready` and `await_suspend`,
  a promise's `unhandled_exception` and `final_suspend` and its awaiter, a clock's
  `now()`. Expected: a function that only returns values (a line-rate parser, a
  predicate, a data-plane `process`, an accessor) and calls nothing that throws or
  allocates from 13i's heap. Forbidden: any other function that calls something that may
  throw (a throw through it terminates, at run time only: E9's gates run
  `clang-tidy-20 bugprone-exception-escape`, R4). Conditional `noexcept` in a template
  over a concept whose implementations differ. A narrow contract may stay `noexcept`:
  vtr's assertions panic, they do not throw.
- **16. Coroutine patterns.** No `co_await` in a handler ([expr.await]/2): a retry loop
  records the failure, leaves the `catch`, then suspends (`io::pause_until`), so a
  failure is never a spin. A service loop (an accept loop, `dhcp::client::run`, a
  connection loop) catches `vtr::failure` at its top, counts it and suspends before
  retrying; what escapes a detached task panics (item 6), unless its starter's hook takes
  it (`detached_hook::on_failure`). `when_all` and `task_scope`: the join waits for every
  child's terminal completion, then rethrows the first exception; later ones are
  released (a `task_scope` counts them). A `task_scope`'s first failure requests
  cancellation of the others through its token; `when_all` owns no cancellation source,
  so its other children run on unless the caller gave them a token it cancels (E7). A
  `when_any` entry that throws ends the race as a return would. A coroutine that observes `canceled` returns its own value form;
  it throws `state_conflict` (`canceled`) only where its contract is to produce a result
  and its caller did not ask for the cancellation, and documents it. Across cores
  nothing is thrown: a cross-core request completes on its home core with a value
  (`errc` and the detail), and the requester may raise the same kind.
- **17. Conversion boundaries**, each named in its README: a sans-I/O protocol core
  whose failure must still produce output (`tls::connection::receive` writes the alert,
  `http2`'s connection input queues GOAWAY, `quic`'s connection input
  CONNECTION_CLOSE: the deep chain inside throws, one `try` at the entry turns it into
  the step, and the driver sends the output and then throws the same failure); a
  cross-core completion; a fuzz entry (item 8); the HTTP server's handler boundary
  (item 19). `catch (...)` is allowed only at these, at a detached task's top (which
  panics) and in tests; anywhere else a lint rule refuses it (E9's gates, R13). A
  handler in library code does no I/O (it cannot `co_await`) and calls nothing that
  throws, so nesting stays within the pool (R12).
- **18. Primitive libraries stay values where their caller decides.** `crypto`'s checks
  of a peer's key are a check's "no" (a value); `tls` raises the alert one frame up.
  `crypto` throws only for its own failures (entropy) (R15). A media library's
  `process` is a `noexcept` value API; only its configuration throws (R11). A driver's
  completion path stays `noexcept`; its initialisation throws.

The handler boundary, for `http` and 12d's `web`:

- **19. What the server does with a handler's exception.** A handler (any kind: buffered,
  buffered coroutine, streaming; and `web`'s router, which is a buffered handler to the
  server) may throw any type. `http`'s server catches at the one place it invokes (or
  awaits) the handler; the `catch` only records the failure (it cannot `co_await`), and
  after leaving it the server:

  | When the exception left the handler | Response | Connection |
  |---|---|---|
  | Nothing of the response was sent (every buffered handler; a streaming one before its head) | the response buffer is discarded and replaced by `500 Internal Server Error` with an empty body, written from the server's fixed head (no arena, no heap) | stays open: kept alive by the usual rules once the request body is consumed (a buffered request already is; a streamed one is drained, or the connection closes if the client still waits for `100 Continue`) |
  | The streaming handler's head was sent | none: its status cannot change | aborted (a TCP RST where the stream can send one), never a graceful close, so the client sees a truncated message and not a complete-looking one (an HTTP/1.0 close-delimited body would otherwise look whole); no last chunk is sent |
  | The failure was the connection's own stream (the body reader or response writer threw `connection_failure` or `io_failure`) | none | closed, counted as the stream failure it is |

  A stream that can send a reset says so with `abort()` (the refinement
  `io::abortable_stream` of `io::byte_stream`: `noexcept`, it queues the RST and releases
  the stream without awaiting, so the server calls it after leaving the `catch`); the
  native TCP stream, io_uring's TCP socket and the simulated stream have it, and a stream
  without it (a serial line, TLS until it forwards one) is closed instead.
  Amended (2027-01-01, phase 16): behind the head, only an answer that nothing but the
  close ends (HTTP/1.0 without a length) is reset, after a wait when a whole answer went
  before it. Chunks without a last one, or fewer bytes than the `Content-Length`, close in
  good order: the missing end shows the cut, and a reset could take the answer before it
  along. The body
  never carries `what()` or a type name: that would leak internals to the client. Each case is counted in `server_stats` (`handler_failures`), and a handler
  that declares `void on_failure(const request_head&, const std::exception*) noexcept`
  (detected at compile time, as `unix_time()` is) is called inside the `catch`, with
  `nullptr` for an exception not derived from `std::exception`; one that does not
  declare it pays nothing. HTTP/2 applies the same table per stream: `500` before
  HEADERS, `RST_STREAM` with `INTERNAL_ERROR` after, and the connection survives.
- **20. No `web::http_error`.** A status the handler chooses is an outcome, returned as a
  value (`web::result<T, Errors...>`, `web::status{404}`, `web::not_found()`), so the
  declared set stays visible to the type (and to OpenAPI), and a client cannot choose
  how often the server throws (a GET for a missing id is at request rate, item 4.3).
  The router's own rejections (400 for a capture or query that does not convert, 404,
  405 with `Allow`, 406 and 415 from a header predicate, 413 and 422 for JSON, 500 when
  the arena cannot hold a decoded value) are values written in plain code, as
  `research/web-minimal-api.md` section 4 has them; the router adds no `try`. A thrown
  failure is always 500: a handler that wants another status for a failure catches it
  and returns that status. A deep helper that finds nothing returns `std::optional`
  (item 12) and the handler maps it.
- **21. Exceptions and the per-request arena** (`plan/rules.md`, "Per-request arenas").
  The arena's lifetime encloses the handler boundary: the server resets or releases it
  after the `catch` has ended and the 500 is formed, before the next request on the
  connection, and never during unwinding. Unwinding destroys the handler's frames
  (allocated from the arena through `std::allocator_arg`) before the `catch` runs; an
  arena's deallocation is `noexcept` and does nothing or moves a bump pointer back. An
  exception object is destroyed at the end of the `catch`, so even an application type
  that refers to arena memory is gone before the arena is reset, and `on_failure`, which
  runs inside the `catch`, may read it; vtr's kinds hold no such pointer (item 9).
  Arena exhaustion follows the resource policy: the arena's own `allocate` returns its
  empty form, which the router answers as a 500 value; a standard allocator over the
  arena (for a container) must throw, and throws `std::bad_alloc`, which reaches item
  19's boundary as a 500. No request's exception reaches the next request's arena.

The transition:

- **22. What changes when.** Until E6 removes `-fno-exceptions -fno-rtti` from
  `vtr_profile`, nothing in library code throws, catches or uses `dynamic_cast` or
  `typeid` (it does not compile), and decision 0004's forms remain in the code: code
  written before then returns its failures as values, but classifies each failure and
  outcome by item 4 in its comments, so E9's conversion is mechanical. E2 keeps the
  unwind tables in the no-OS images (the freestanding toolchain files'
  `-fno-asynchronous-unwind-tables`/`-fno-unwind-tables` and the linker scripts' discards
  of `.eh_frame*` and `.ARM.exidx*` go) and adds the post-link check; E3 to E5 and E4b
  build the runtime; E6 removes `-fno-exceptions -fno-rtti` from `vtr_profile` and the
  toolchain files, re-baselines the footprint gates and changes
  `freestanding_link_probe` (item 7), and the interim sentences in the rules are deleted
  in its commit; E7 makes `task<T>` propagate; E8 lands item 9's types and the I/O
  concepts and contract suites (the research's section 3 is its starting point), after
  which new code throws; E9 converts the libraries by layer.

## Consequences

- Accepted pay-for-use costs, which every image pays because exceptions are not a
  feature to select: unwind tables of 3 to 13% of code (14 to 22% on RV32); the in-tree
  runtime, estimated at 10 to 20 KB of code on 64-bit and 5 to 10 KB on Cortex-M; an
  exception pool of four slots per core (about 640 bytes on 64-bit); 30 to 60 bytes of
  type-info per polymorphic class; an `exception_ptr` in every `task` promise (8 bytes
  on 64-bit) and a landing pad per frame; GCC's coroutine code 13 to 15% larger on the
  constrained images. E6 and E7 measure each and re-baseline the gates.
- Each failure costs 3 to 60 times a returned value, which is why item 4 keeps
  line-rate input, outcomes, waitable exhaustion and cancellation as values. Connection
  failures throw at connection rate (R3), bounded by the accept path; E9's net and http
  sub-items add a connection-churn benchmark.
- Deep synchronous chains (HPACK, the TLS handshake parser, FAT metadata walks) lose
  their propagation lines (445 across the tree) and shrink.
- A wrong `noexcept` now terminates at run time; E9 removes `noexcept` from every path
  that will throw (8,252 in library code today) and its gates run
  `bugprone-exception-escape` (R4).
- The runtime is about 3,600 lines of in-tree code to keep correct, with fuzz targets
  for its CFI and LSDA parsers.
- Revisit item 5 for a path whose measured growth cannot be flattened; revisit item 2's
  pool size if E6's nesting test or a composition needs more than four slots.
- E7's measurement
  ([e7-image-sizes.md](../../research/cxx-exceptions-rtti-noos/e7-image-sizes.md)):
  propagation costs the M1 images 20 to 26 KB over E6 (40 KB on `web_app_kernel`, which
  had no unwinder before), about 19 KB of it the unwinder; the `noexcept` executor loop
  alone saves 19 to 21 KB. In the pool, an exception stored in a promise, a scope or an
  `exception_ptr` across a suspension holds one slot, and a rethrow through an await a
  second until the next frame's handler ends: two held while a third propagates fill
  four slots. A task's exception never crosses a core by construction (an executor
  resumes only its own tasks), and the runtime panics if one is used on another.

## Evidence

- The research notes in Context (2026-12-13), with their measurements and probes.
- Probe for item 9 (2026-12-13, `tools/probe.py`, GCC 14 and clang 20, x86-64): a root
  laid out as item 9 says (vtable, domain pointer, 16-bit code, 16-bit detail) is 24
  bytes; `std::is_trivially_copyable_v` is false for it (a polymorphic class) and
  `std::is_nothrow_copy_constructible_v` true; a kind raised through an out-of-line
  `[[noreturn, gnu::cold]]` helper is caught both as the root and as
  `const std::exception&`.
