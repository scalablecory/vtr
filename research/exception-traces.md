# Logical stack traces and the exception model

- **Observed:** 2026-12-14. GCC 14.2 (`/usr/bin/g++-14`) and Clang 20 (`/usr/bin/clang++-20`)
  with libstdc++ 14 (Ubuntu's `libstdc++.so.6`); valgrind's callgrind for instruction
  counts. Web sources read on 2026-12-14, each at its default branch or latest published
  revision as listed below.
- **Sources:**
  - folly, GitHub main (read 2026-12-14): folly/tracing/AsyncStack.h and AsyncStack-inl.h
    (the frame and root structures, push and pop), folly/coro/Task.h (the awaiter's
    `await_suspend`, the final awaiter, `resumeCoroutineWithNewAsyncStackRoot` from the
    executor), folly/coro/ViaIfAsync.h (`co_withAsyncStack` for foreign awaitables),
    folly/coro/scripts/co_bt.py (the gdb and lldb `co_bt` and `co_async_stack_roots`
    commands), folly/debugging/symbolizer/StackTrace.h (`getAsyncStackTraceSafe`), and
    folly/debugging/exception_tracer (README, ExceptionTracerLib.cpp,
    SmartExceptionStackTraceHooks.cpp, SmartExceptionTracer.cpp). The Meta engineering
    blog's async stack trace series could not be read (an empty page).
  - libunifex, GitHub main (read 2026-12-14): include/unifex/async_trace.hpp,
    continuations.hpp, tracing/async_stack.hpp, tracing/get_async_stack_frame.hpp,
    task.hpp, doc/debugging.md.
  - WG21: P2370R2 "Stacktrace from exception" (2022-01-11); P2490R3 "Zero-overhead
    exception stacktraces" (2022-02-28); P3166R0 "Static Exception Specifications"
    (2024-03-16); P2300R10 `std::execution` (read in part: its first third). P0709R4
    (Sutter, "Zero-overhead deterministic exceptions") could not be read (the PDF did
    not extract); what is said of it below is from P3166R0 and P2490R3, which cite it.
  - Boost.Stacktrace's release documentation (stacktrace.html, getting_started.html,
    configuration_and_build.html, theoretical_async_signal_safety.html; "Copyright
    2016-2025").
  - Clang's documentation (read 2026-12-14): DebuggingCoroutines.html ("The ABI of a
    coroutine", "Devirtualization of coroutine handles", "Tracking the exact suspension
    point", "Async stack traces", the gdb and lldb scripts), AttributeReference.html
    (`coro_await_elidable`, `coro_await_elidable_argument`); LLVM LangRef (`swiftasync`).
  - Swift: docs/ABI/CallingConventionSummary.rst (the async context register).
  - Rust: docs.rs async-backtrace 0.2.7; tokio's `runtime::dump` and `Trace`.
- **Reproduced:** yes, on the development machine at load 14 (two build-heavy workers;
  callgrind counts instructions, which load does not change). The probes are in
  `exception-traces/`: `async_trace_probe.cpp` (six variants of async-frame
  bookkeeping, the capture at `__cxa_throw`, the walk, the costs) run by `run.py`, and
  `interpose_probe.cpp` (does ELF interposition see libstdc++.so's own throws). Each
  file's header gives its commands.

## 1. The question

Decision 0105, as amended when the capture moved to the runtime's throw, records the
machine stack at every `__cxa_throw` of a program that opts in (`--wrap`), and a catch
finds the record by the thrown object's address. What it cannot show: a throw in a
coroutine resumed by the executor has the executor's loop and one resume function on
the machine stack, so who awaited whom is lost. The owner asked for that logical chain,
for every throw, through coroutines, with nothing added at throw or call sites, and for
the exception model to be the best available.

What the probe's throw shows without async frames (Clang 20, -O2; GCC's is the same
with `.actor` for `.resume`):

```
__wrap___cxa_throw
parse_header(int)
read_request(int) [clone .resume]
run_ready()                       <- the executor's loop
int run<int>(task<int>)
main
```

and with them (variant 3, both compilers):

```
read_request(int)  awaited at handler(int) [clone .resume] (async_trace_probe.cpp:344)
handler(int)       awaited at join(int) [clone .resume]
join(int)          awaited at connection(int) [clone .resume] (async_trace_probe.cpp:382)
connection(int)
```

## 2. Findings by topic

### 2.1 `await_transform`
A promise's `await_transform(expr)` is applied to the operand of every `co_await` in that
coroutine's body ([expr.await]); it can wrap any awaiter, so bookkeeping reaches every
await without changing a call site. What it sees: the operand (the awaitable, by type and
value) and, through `this`, its own promise. What it does not see: the call site's
address (no builtin gives the current PC; `__builtin_return_address(0)` inside an inlined
`await_transform` is the resume function's caller, the executor), the source location
unless a defaulted `std::source_location` parameter is added, or the awaiting coroutine's
caller. It does not see `initial_suspend`, `final_suspend` or `co_yield`'s implicit
awaits; those are the promise's own. Two costs the probe measured:
- the wrapper holds a pointer to the promise across the suspension, so a frame whose
  live awaiter is wrapped grows by a word (Clang's chain 336 to 352 bytes, GCC's 464 to
  496);
- passing a `[[clang::coro_await_elidable]]` task through `await_transform` keeps HALO
  only if the parameter is `[[clang::coro_await_elidable_argument]]` and the task is
  returned unchanged: the probe does so, and Clang still allocates one frame for the
  whole five-coroutine chain.

Freestanding, single core: nothing needed beyond the language. In the tree: `coro`'s
promise base would own the overloads; a coroutine type outside `coro` (`web`'s
`handler_task`) derives from the same base.

### 2.2 Boost.Stacktrace
Capture is by compiler intrinsics or the unwinder; symbolization backends are
`libbacktrace`, `addr2line` (a child process), `windbg`, `basic` (dladdr) and `noop`,
chosen at build time or by the CMake target (configuration_and_build.html, "Header only
options"). `stacktrace::from_current_exception()` returns the trace taken where the
exception being handled was thrown; it needs the `boost_stacktrace_from_exception`
library linked or preloaded, works "only on some of the popular C++ runtimes for POSIX
systems with libbacktrace and for Windows", stores a trace with every exception
("may increase memory consumption"), and is switched per thread with
`this_thread::set_capture_stacktraces_at_throw` (getting_started.html, "Stacktrace from
arbitrary exception"). The pages read do not name the hook. On async-signal safety the
documentation says that in theory walking without decoding is safe and in practice it
is not (deadlocks on Windows and on POSIX when a signal lands during a throw), and that a
handler should not capture (theoretical_async_signal_safety.html). Nothing about
coroutines. For vtr: a hosted-only library (heap, threads, dladdr, files), third-party,
and machine frames only; its useful lesson is P2370's, below: keep the trace with the
exception, switchable at run time.

### 2.3 folly's async stack traces and exception tracer
Mechanism (AsyncStack.h, Task.h):
- `AsyncStackFrame` is three pointers (24 bytes on x86-64): the parent frame, the
  instruction pointer (the awaiting site), and the stack root (valid only for the top
  and bottom frames). It lives in every `TaskPromise`.
- `AsyncStackRoot` is four words: the top frame (atomic), the next root, and the machine
  frame pointer and return address of the code that installed it. A thread-local root
  pointer (a pthread key, `folly_async_stack_root_tls_key`, read by the debugger script)
  points at the innermost root.
- `Task`'s awaiter `await_suspend` is `FOLLY_NOINLINE`: it records
  `__builtin_return_address(0)` as the child frame's instruction pointer, makes the
  parent the child's parent and moves the root's top frame to the child (a release
  store). The final awaiter pops back to the parent. An executor resuming a task installs
  a fresh root (`resumeCoroutineWithNewAsyncStackRoot`). A foreign awaitable goes through
  `co_withAsyncStack`, which wraps it in a coroutine per await (one frame allocation).
- A walker starts from the thread's root, follows parents to the bottom frame, takes its
  root's machine frame pointer and continues the machine walk there, stopping at the next
  root: async and machine frames interleaved. `getAsyncStackTraceSafe` does this in
  process and is documented as async-signal-safe; `co_bt.py` does it in gdb and lldb from
  the TLS key (x86-64 Linux only: it reads `rbp` and `fs_base`).
- The exception tracer interposes `__cxa_throw`, `__cxa_rethrow`, `__cxa_begin_catch`,
  `__cxa_end_catch` and `std::rethrow_exception` (`dlsym(RTLD_NEXT)` in dynamic
  builds, `__wrap_` in static ones). The "smart" tracer's throw callback captures the
  machine trace and the async trace, stores them in a process-wide map keyed by the
  thrown object, and replaces the exception's destructor with one that erases the entry
  and calls the original: the record lives exactly as long as the exception. A catch
  gets them back from an `exception_ptr` or the object.

Cost: per task await a noinline call, the return address, a few stores and one release
store; per frame 24 bytes. folly publishes no numbers in the sources read. Freestanding:
no (pthread keys, a heap map, ELF and DWARF for symbols); single core: the atomics and
roots per thread are surplus. In the tree: the right capability and the right exception
attachment (the destructor trampoline); its root-per-executor scheme needs every
resume site's cooperation, which the probe shows to be fragile (2.5).

### 2.4 libunifex and P2300
libunifex has two prototype mechanisms (doc/debugging.md calls them a "prototype
implementation of async stack-traces"):
- `async_trace`: an on-demand breadth-first walk of the receiver graph, where each
  receiver opts in by customizing `visit_continuations` (the default is empty, so the
  walk stops at the first receiver that does not); it yields a vector of entries
  (depth, parent, type name, address) as a sender's value. Nothing happens at a throw.
- tracing/async_stack.hpp: folly's `AsyncStackFrame` and `AsyncStackRoot` ported, with
  `task`'s promise answering `get_async_stack_frame` and its awaiter pushing and popping
  frames, unless `UNIFEX_NO_ASYNC_STACKS`.

P2300R10, in the part read, has no async-stack or tracing query (the environment queries
are the stop token, the scheduler and the completion scheduler), and the 2024 and 2025
WG21 indexes list no paper with "stack" or "trace" in its title. So the standard offers
nothing to build on; libunifex's receiver queries are an on-demand dump, not a trace at
a throw.

### 2.5 Intrusive frames and the root: who sets it
Every design that captures the chain at a throw must know the running coroutine at that
moment. Three ways were measured (`async_trace_probe.cpp`):
- Variant 1, nothing tracked: the walk starts where the exception first leaves a
  coroutine (`unhandled_exception` knows its promise). The chain is the same as the full
  tier's for every exception that crosses a coroutine boundary, at no cost on the
  success path; a throw caught in the coroutine that threw has none.
- Variant 4, a root the dispatcher clears (folly's model): each await sets the current
  frame on resume; the executor clears it after each resume. In the inline-resume case
  (a coroutine resuming another, as an event's `set` resumes its waiter) the probe's trace
  named the parked waiter as the throwing frame: a stale root is a wrong trace, and
  vtr has 41 direct `resume()` sites outside its executor that would each need the
  clear.
- Variant 5, enter and leave per frame: each frame saves the current frame on resume
  (`outer`) and restores it on suspend. Self-contained in the promise and its
  awaiters; the inline case gives the resumer's chain.

A single-core cooperative executor makes this cheaper than folly's: no atomics (nothing
else reads the root while the core runs), no per-thread lookup (a global on a single
core), and no root per dispatch.

### 2.6 Other references
- **C++23 `std::stacktrace` and P2370.** `std::stacktrace` (C++23) is hosted and
  allocating; libstdc++'s needs `-lstdc++exp`. P2370R2 proposes
  `std::stacktrace::from_current_exception()` and a per-thread switch
  (`std::this_thread::set_capture_stacktraces_at_throw`), implemented by changing
  `__cxa_allocate_exception` or `__cxa_throw` (section II; a prototype, libsfe, replaces
  them by `LD_PRELOAD`); its benchmark puts the switch's cost in the noise (section IV.A)
  and it recommends capture off by default in release builds (V.A). R2 records no
  adoption.
- **P2490.** Captures during the handler search phase, only for a handler marked
  `[[with_stacktrace]]`: zero cost until a handler asks. Its own section 3 says a
  rethrow truncates the trace at the rethrow and coroutine paths lose it (3.3, 3.4),
  which rules it out here: every failure through a vtr coroutine is rethrown once per
  frame.
- **LLVM and GCC coroutine frames.** Clang's documentation ("The ABI of a coroutine")
  places the resume and destroy pointers at offsets 0 and 8 and the promise 16 bytes in;
  the probe found GCC 14 the same (its walk names every frame). The documentation's
  gdb and lldb scripts (`coro bt`) walk a library's `continuation` field in the
  promise, so they need the library's cooperation, as vtr's header gives; Clang 21 adds
  `__coro_resume_N` labels per suspension point. Its suggestion for the exact suspension
  point is a noinline `await_suspend` storing `__builtin_return_address(0)`, the
  probe's variant 3. Debug info for frames is incomplete in optimized builds.
- **`__builtin_return_address` and `__builtin_frame_address` in `await_suspend`**
  (probe, both compilers): in a noinline `await_suspend`, the return address is in the
  awaiting coroutine's resume function at the `co_await` (`addr2line` gives its line);
  inlined, it is the resume function's caller. The frame address is the machine stack
  of whoever resumed the coroutine (0x7ffc...), unrelated to the coroutine frame (heap,
  or the caller's frame under HALO).
- **HALO.** Under Clang 20 -O2 the probe's five-coroutine chain allocates one frame (the
  root's); the elided children keep their own header and promise inside it, and their
  destroy pointer is the `.cleanup` function. The walk is the same with and without
  elision.
- **Swift.** The async context is a dedicated register (r14 on x86-64, x22 on ARM64;
  CallingConventionSummary.rst), and LLVM's `swiftasync` parameter "triggers the
  creation of a target-specific extended frame record to store this pointer" (LangRef):
  the machine frame records where the async context is, so a frame-pointer walk finds
  the async chain with no bookkeeping. How the flag is encoded and how lldb and Swift's
  backtracer use it was not confirmed first-hand. This is the design to want from a C++
  compiler: then section 2.5's stores go.
- **Rust.** async-backtrace's `#[framed]` wraps an async function's future so a task dump
  can print the tree of frames (`taskdump_tree`); its docs advise framing only spawned
  futures to keep the overhead down. tokio's task dump (unstable, Linux) polls each task
  in a tracing mode where leaf futures return `Pending` at their yield points and a
  backtrace is taken per leaf; symbolizing takes "often over 100 milliseconds". Both are
  on-demand dumps of waiting tasks, not traces of a failure.
- **DWARF-based async unwinding.** None found: no DWARF operation or proposal describes
  the coroutine chain. Recovering the frame pointer of a resume function from its
  location list at a throw would need DWARF in the image and still fails where the
  variable is optimized out.

## 3. Measurements

All from `run.py` (both compilers, -O2, `-no-pie`), instruction counts by callgrind as the
difference between 11,000 and 1,000 iterations, divided by 10,000. Code bytes are the
probe's `child_loop` coroutine (one awaited child task in a loop) and `leaf_loop` (one
leaf awaiter that does not suspend), all of each coroutine's functions.

| Variant | What it adds | Frame bytes, chain (Clang / GCC) | child_loop code (Clang / GCC) | leaf_loop code | Instructions per child await (Clang / GCC) | per leaf await |
|---|---|---|---|---|---|---|
| 0 | nothing (`vtr::task` today) | 336 / 464 | 485 / 819 | 216 / 397 | 62 / 259 | 5 / 8 |
| 1 | tagged continuation | 336 / 464 | 492 / 823 | 216 / 397 | 64 / 260 | 5 / 8 |
| 2 | 1 + current frame, cleared on suspend | 352 / 496 | 542 / 887 | 249 / 465 | 71 / 267 | 8 / 14 |
| 3 | 2 + await site (return address) | 392 / 536 | 580 / 891 | 246 / 465 | 79 / 276 | 8 / 14 |
| 4 | 2, the dispatcher clears instead | 352 / 496 | 527 / 871 | 249 / 449 | 72 / 268 | 8 / 14 |
| 5 | 2 with `outer` restored | 392 / 536 | 633 / 917 | 270 / 485 | 82 / 277 | 10 / 16 |

GCC never elides a task frame, so its child await includes `operator new` and `delete`
(259 instructions); Clang elides it (62). The chain is five coroutines: one frame
allocated under Clang, five under GCC.

Which variants give the right chain (the probe's three throws: through three awaits and
a join; caught in the coroutine that threw; caught after the coroutine resumed a parked
waiter inline):

| Variant | Through awaits | Caught where thrown | After an inline resume |
|---|---|---|---|
| 0 | none | none | none |
| 1 | 4 frames | none | none |
| 2, 3 | 4 frames | 2 frames | none (cleared by the waiter's suspend) |
| 4 | 4 frames | 2 frames | wrong: names the parked waiter |
| 5 | 4 frames | 2 frames | 2 frames, right |

So variant 5 is the only tracked shape that is right in every case; its cost over the
baseline is 5 (Clang) to 8 (GCC) instructions per leaf await, 18 to 20 per task await,
54 to 88 bytes of code per leaf await site and 98 to 148 per task await site, and two
words in a frame whose awaiter is wrapped (`outer`, and the wrapper's promise pointer).
The await site (variant 3) adds a word per frame and about 8 instructions per task
await.

Per throw (the probe's `throws` mode: one throw three awaits deep, rethrown by each await
and once through the join's `exception_ptr`, caught and looked up):

| | GCC 14 | Clang 20 |
|---|---|---|
| no capture | 62,623 | 65,589 |
| machine trace at `__cxa_throw` (16 frames) | 80,713 | 84,699 |
| machine trace and async walk (variant 4) | 80,976 | 84,829 |

The capture costs about 18,000 instructions a throw (29%), almost all of it
`_Unwind_Backtrace`; the async walk adds 130 to 263. The rethrows dominate the
uncaptured cost: decision 0096 item 5's one rethrow per frame.

Linux capture (`interpose_probe.cpp`): a `__cxa_throw` defined in the program, calling
the next definition, saw both the program's own throw and `vector::at`'s throw from
inside libstdc++.so, under GCC 14 and Clang 20. Linked with `-static-libstdc++` the same
definition is a duplicate symbol: interposition is for the shared library, `--wrap` for
static runtimes (images).

Names in an image (`build/kvm-x86_64/vtr/web-app/web_app_uefi.elf`): 299,123 bytes of
text, 512 function symbols, 65,437 bytes of mangled names, 121,348 demangled, 31,244
front-coded (sorted, shared prefixes dropped), 8,272 gzipped; the image has no build-id
note today.

## 4. Comparison

| Design | Logical frames | Every throw | Cost on success path | Freestanding, one core | Lifetime of the record |
|---|---|---|---|---|---|
| 0105 today (machine trace at `__cxa_throw`) | no | yes (opted-in programs) | none | yes | newest 4 by address |
| Boost.Stacktrace `from_current_exception` | no | yes | none | no (heap, dladdr) | the exception's |
| P2370 | no | yes (per-thread switch) | none | no (std::stacktrace) | the exception's |
| P2490 | no | only handlers that ask | none | no | lost by rethrow |
| folly async stacks + smart tracer | yes | yes | 24 B/frame, call + stores per task await, root per dispatch | no (TLS key, heap map) | the exception's |
| libunifex `async_trace` | on demand only | no | receiver opt-in | n/a | n/a |
| Swift async frames | yes | (no exceptions) | the ABI's context register | yes | n/a |
| vtr boundary tier (variant 1, untagged) | yes, for every exception leaving a coroutine | yes | none | yes | per slot (item 6) |
| vtr full tier (variant 5 + sites) | yes, everywhere (throw, panic, terminate, debugger) | yes | 2 to 3 words/frame, 5 to 8 instructions per leaf await, 18 to 28 per task await | yes | per slot |

## 5. Recommendation

The best design available today is two tiers over one frame header, with the record kept
beside the exception (decision 0107):

1. **The header and the link cost nothing.** Every vtr promise starts with an async frame
   whose first word is the continuation it already stores; promises are at most
   16-aligned, so header and frame convert by a constant; a vtr task may only be awaited
   by such a promise, so no tag is needed. The walk follows continuations and names each
   frame by its destroy pointer. HALO does not change it.
2. **The boundary tier is always there when traces are linked.** The first coroutine an
   exception leaves attaches its chain to the exception's record: the capture wraps the
   out-of-line function `unhandled_exception` already calls with the stored exception's
   address, and reaches the header from it. Nothing is added to a program without the
   capture, and nothing to the success path of one with it; every exception a web
   handler throws reaches its boundary this way.
3. **The full tier is a build option.** Enter and leave per frame (variant 5), so the
   capture at `__cxa_throw`, the panic and terminate handlers, the debugger and a profiler
   all know the running coroutine; plus the await site of each frame. Its cost is
   measured above; a build-wide option because it is inline code in every coroutine.
4. **The record lives with the exception**: one per pool slot in an image; on Linux,
   folly's destructor trampoline in a bounded table. No live exception loses its trace.
5. **Linux captures by interposition**, not `--wrap` plus `-static-libstdc++`
   (0105's +225 KB in hello_web goes).
6. **Causes, joins, cores, debuggers and names** complete it: `std::throw_with_nested`
   in images and printed as "caused by"; `when_all` and `task_scope` keep the dropped
   failures' traces as values; a cross-core completion carries an origin token; gdb and
   lldb commands; a build id and an offline symbolizer, with an embedded front-coded
   table for an image that shows names itself.

Why each alternative loses: folly's root per dispatch is wrong under inline resumes and
needs every resume site's help, and its per-frame 24 bytes buy nothing the continuation
does not already hold; tagging the continuation (variant 1 as written) costs a mask at
every final suspend that a compile-time rule removes; P2490 loses the trace at the first
coroutine rethrow; Boost.Stacktrace and P2370 trace machine frames only and need a hosted
runtime; libunifex's dump is on demand; DWARF-based recovery needs debug info in the
image and fails where the frame variable is optimized out; Swift's design needs a
compiler ABI C++ does not have.

What would make it better still, and needs something vtr does not have:
- **A compiler that records the running coroutine's frame in the machine frame record**,
  as Swift's async frames do: the full tier's stores would go, and the walk would start
  from the unwinder. No such Clang or GCC option exists; worth proposing upstream.
- **A propagation that skips the rethrow per frame** when the awaiting coroutine has no
  handler around the await: the compiler knows (the resume function's call-site table),
  the library does not. The rethrows are most of a failure's cost (62,623 instructions
  for one throw and four rethrows against about 15,000 for one throw in
  `cxx-exceptions-hot-paths.md`'s TCP case).
- **A per-core base register on multicore images** (a hal piece) so the full tier's
  current frame is one instruction away, as `thread_local` is on Linux.

## 6. The exception strategy

Judged against the alternatives (decision 0096 refused several of these for the tree's
reasons; the question here is whether anything is better now):
- **P0709, static exceptions (`throws`, `std::error`)**: not adopted, no shipping
  implementation; P3166R0 (2024) and P2490R3 cite it as the earlier proposal. P3166R0,
  static exception specifications (`throw(E1, E2)`, `throw(auto)`, `declthrow`, template
  catch), is an early-stage proposal published for feedback. Neither is available; both
  would mostly shrink the throw and catch, not change where vtr throws.
- **`std::expected` everywhere**: the model 0096 replaced; 0096's evidence stands
  (deep chains shrink with exceptions; coroutine APIs would carry two error mechanisms).
- **P2300's `set_error` channel**: an error is delivered to the receiver as a value
  without unwinding, which is exactly what removes the rethrow per frame; but it is a
  sender/receiver model, not coroutines, and inside a coroutine (`task` of a sender
  library) an awaited error is rethrown as here. It is the right model for the fast
  path in section 5's second "better still"; not a reason to change the error model.
- **The table-based model in images**: its costs are recorded (E2's unwind tables, E7's
  images +20 to +26 KB, 2.4 to 6.3% back with elision) and are pay-once; the in-tree
  runtime gives vtr the hooks this record needs (slot-indexed records, the `--wrap`).

So 0096's model stands: it is the best available. What a world-class model adds is in
decision 0107: a trace for every throw with its async chain, records tied to the
exception's lifetime, causes, traces kept by joins, an origin across cores, debugger
commands, and names in images. 0107 writes these as a proposed amendment to 0096 items
5, 11 and 16.

## 7. What it implies for vtr

- Decision record: [0107](../design/decisions/0107-logical-stack-traces.md) (proposed).
- Plan: [phase 13j](../plan/phase-13j-exceptions.md)'s logical-trace items T1 to T9, and
  [phase 12d](../plan/phase-12d-application-libraries.md)'s error page sub-items (b) and
  (c) rewritten to them.
- The probe's own lesson for tests: a trace test must cover the inline-resume case (a
  waiter resumed by an event's `set`) and an elided chain under Clang, both of which
  break a naive design.
