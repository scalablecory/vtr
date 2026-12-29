# Phase 13j: designing vtr around C++ exceptions, with RTTI

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

vtr moves from error values everywhere to C++ exceptions as its error mechanism, with
RTTI, in every build: hosted, freestanding and simulated. Exceptions are not an opt-in mode. Each API is
designed around them, and error values remain only where this phase's taxonomy says an
error value is the right design. The owner's direction (2026-12-13): the whole library
uses exceptions, appropriately, and the phase is done before any hardware work (phase
15). It is part of M8, first, so that the Raspberry Pi drivers are written
exception-first (`plan/milestones.md`, "The milestones after M4"); the traces hello-web's
error page needs (T1, T2, T3, T6 and T9) moved to 12g (M5) on 2026-12-17. E1 to E8 ran
in the priority lane right after 13h, before 12d's `web`, so that 13i, 12d and later
work is written exception-first rather than converted.

Background:
- [research/cxx-exceptions-hot-paths.md](../research/cxx-exceptions-hot-paths.md):
  measurements, taxonomy, migration path. It assumed an opt-in mode; decisions 1 and 5
  below replace that.
- [research/cxx-exceptions-rtti-noos.md](../research/cxx-exceptions-rtti-noos.md): the
  runtime's parts.

What the measurements say, and so what the design must respect:
- Exceptions shrink deep synchronous chains (HPACK's decoder lost 16 to 22% of its code
  on 64-bit; a plain six-deep chain about half).
- They gain nothing in flat parsers that fail in place.
- Carried through coroutines, they cost one rethrow per frame and grow code 53 to 183%.
- Each failure is 3 to 60 times dearer than a returned value.

## Decisions (Claude, under the owner's direction, 2026-12-13)
1. **Exceptions are on everywhere.** `-fno-exceptions` leaves `vtr_profile` once the
   runtime works on every no-OS target (E6). Hosted builds use the toolchain's runtime;
   no-OS images use the in-tree one. The footprint gates are re-baselined with tables
   counted, and the M1 images' size before and after is recorded.
2. **The no-OS runtime is in-tree** (the from-scratch rule):
   - a DWARF CFI unwinder for x86-64, AArch64 and RV32;
   - an EHABI unwinder for Cortex-M;
   - the personality routine and LSDA parser;
   - the `__cxa_*` layer.

   Exception objects come from a fixed per-core pool, independent of 13i's heap, so a
   throw never allocates and `std::bad_alloc` can always be thrown. Exhaustion of that
   pool is a panic. The runtime uses no TLS.
3. **RTTI is on everywhere** (the owner, 2026-12-13). `-fno-rtti` leaves `vtr_profile`
   with `-fno-exceptions`. The no-OS runtime implements the `__cxxabiv1` type-info
   classes (`__class_type_info`, `__si_class_type_info`, `__vmi_class_type_info`, the
   fundamental and pointer type-infos), `__dynamic_cast`, `typeid` and `std::type_info`
   comparison. The personality routine matches handlers through them, as the platform
   ABI does.

   vtr's own exceptions form one hierarchy, rooted in a base that carries the
   `io::error` code. This is an API convention, not a limit of the runtime: any type may
   be thrown and caught. `dynamic_cast` is allowed where a design needs it. It is not a
   substitute for static composition on a hot path ("Strict pay-for-use").
4. **What throws and what stays a value** (the taxonomy):
   - **Throw:** failures, meaning an operation that could not do what it promised.
     These include I/O failure, a reset or timed-out connection, malformed stored input
     (file systems, devicetree, images), and connection-fatal protocol errors.
   - **Stay a value:** outcomes that are not failures. These are would-block, end of
     stream, an incomplete parse, a lookup that found nothing, and a refused optional
     request.
   - **Stay a value:** rejecting input a peer sends at line rate (a bad checksum or
     frame, a malformed datagram, an HTTP 400). Otherwise a peer chooses how often vtr
     pays for a throw. These parsers report a value to a caller one frame up, which
     counts and drops.
   - **Panic:** contract violations stay panics.
   - **Exhaustion:** a full pool or queue stays a value where the caller can wait or
     retry ("Failures are not timeouts"). It throws only where the caller cannot
     sensibly continue.
5. **Exceptions propagate through coroutines.** `task<T>` carries an exception across
   `co_await` with standard semantics. Cancellation stays a value (`io::error`
   `cancelled`), not an exception.

   Its cost is measured on the M1 compositions and recorded: one rethrow per frame, and
   the per-frame handler. Where a measured hot coroutine path grows past its footprint
   or benchmark budget, the fix is to flatten that path, not to remove propagation.
6. **`noexcept` boundaries:**
   - interrupt handlers;
   - completion and timer callbacks;
   - the executor loop and everything an ISR calls.

   These are checked by `static_assert(std::is_nothrow_invocable_v<...>)` in the
   concepts that accept them (D23, under "Items"). An exception escaping a detached task is a
   panic with the task's name.
7. **The freestanding rule changes** from "no exceptions, RTTI" to "exceptions and RTTI
   through the in-tree runtime" (13i retires the heap part). The rule text in `CLAUDE.md`,
   `plan/rules.md`, `.claude/rules/code.md` and the `new-library` gates changed in E1's
   commit, each beside today's rule; `freestanding_link_probe` and the flags change in
   E6 (decision 0096 item 7).
8. **Fuzz targets** treat an exception escaping the target's documented entry, or of a
   type the entry does not document, as a crash. Executions per second before and after are
   recorded for every parser.

E1's groundwork is in
[research/exceptions-api-conventions.md](../research/exceptions-api-conventions.md):
- a survey of every error site in 99 components, sized per E9 layer;
- API conventions, with three real APIs rewritten;
- the contract-suite changes;
- the rule drafts;
- 16 risks, each with an answer.

Its open readings, settled here (Claude, 2026-12-13, under the owner's direction):
- **R3.** Connection-level failures throw: a reset or timed-out connection, TLS and
  HTTP/2 connection errors. A refused accept and a per-stream reset stay values. This is
  decision 4 as written.
- **R10.** No error that is a value today becomes a panic during E9. Misuse that returns
  an error now throws `state_conflict` or `invalid_argument`.
- **REQ-S5** in `design/requirements.md` changes in E1's commit with the other rule text,
  as decision 7's list.
- **R1.** The error code moves to `core` as `vtr::errc`, and `io::error` becomes an alias.

## Items

*3 done: [in full](done/phase-13j-exceptions.md).*

- [x] E3. The DWARF unwinder (CFI parser and row interpreter, `.eh_frame_hdr` search... (done: plan/done/phase-13j-exceptions.md)
      - [ ] Adversarial review of `libraries/core/unwind` and the three register files
            (the `adversarial-review` skill): not run.
      - [ ] `unwind_bench` numbers in the README: the measurement lock refused a run
            (machine not quiet).
- [x] E4. The personality routine, LSDA parser, `__cxa_*` layer, per-core pool and caught... (done: plan/done/phase-13j-exceptions.md)
      - [x] Non-atomic `exception_ptr` counts... (done: plan/done/phase-13j-exceptions.md)
      - [x] libstdc++'s `std::__throw_*`... (done: plan/done/phase-13j-exceptions.md)
      - [x] A lint rule against `.value()` in... (done: plan/done/phase-13j-exceptions.md)
      - [ ] The `value-call` backlog in `tools/lint/ratchet.json` (`tools/lint/backlog.py
            value-call` counts it): calls of project accessors named `value()` (buffer,
            sync, gpio, bcm2835, rp1) to rename or exempt, and the
            `std::expected::value()` in `hal/rp2350/include/vtr/rp2350/clocks.hpp` (E9).
      - [ ] Adversarial review of `libraries/core/cxxabi` (the `adversarial-review`
            skill): not run.
      - [x] `cxxabi_bench`'s times in the README, beside those of 5be551774 (before
            exceptions came from memory): 7.5 ns as before to throw and catch, 5% more
            for the personality's decision at the last of 32 call sites (2026-12-25).
      - [x] Type-info comparison by name for... (done: plan/done/phase-13j-exceptions.md)
      - [x] From the E2/E3 self-review: the... (done: plan/done/phase-13j-exceptions.md)
      - [x] Phase 2 refuses to install a... (done: plan/done/phase-13j-exceptions.md)
      - [x] The test personality and `__cxa_*`... (done: plan/done/phase-13j-exceptions.md)
- [ ] At E9's start, `research/exceptions-api-conventions/survey.py` moves to
      a new tools/errors/error_sites.py as E9's progress count. It groups by layer, has a
      `noexcept` column, and counts `vtr::raise` as a throw site.
- [ ] E9 gates run `clang-tidy-20 bugprone-exception-escape` (R4: the 8,252 `noexcept` in
      library code terminate only at run time if one is wrong). E7 re-sizes the frame
      pools for `task`'s `exception_ptr` (R7). `http3` is in E9 only once it exists
      (R16).
      - [ ] a lint rule refusing `catch (...)` outside decision 0096 item 17's places
            (R13);
      - [ ] a `source_lint.py` ratchet: a public function that reaches `vtr::raise`
            has a `Throws:` line (item 13); `check_release.py` requires `### Errors`
            in a library that throws (item 14).
- [x] E4b. RTTI in the no-OS runtime (libraries/core/cxxabi): (done: plan/done/phase-13j-exceptions.md)
      - [x] tests against the hosted ABI's results for the same hierarchies: the 91-case... (done: plan/done/phase-13j-exceptions.md)
            - [x] The table on qemu-cortex-m... (done: plan/done/phase-13j-exceptions.md)
            - [ ] A pointer to an incomplete class caught as a pointer to its base: not
                  handled beyond equal types, and no case reaches it.
            - [ ] Three defensive checks no well-formed image reaches survive their
                  mutations (recorded in the spec): the construction-vtable consistency
                  check, a null vtable below a valid whole object, a class compiled
                  without RTTI.
            - [ ] The class walk visits each virtual base once per anchor (from the E4b
                  self-review): it follows every path today, so n stacked virtual diamonds
                  cost 2^n visits and about 12 of them reach `max_class_visits` and panic
                  on a legal hierarchy. Use the src2dst hints -2 and -3 and the `__vmi`
                  diamond flags; a test with 16 stacked diamonds; `dynamic_cast` timed in
                  `cxxabi_bench`.
- [x] E5. The EHABI unwinder and `__aeabi_unwind_cpp_pr0/1/2` for Cortex-M: in... (done: plan/done/phase-13j-exceptions.md)
      - [x] A backtrace from a real Cortex-M... (done: plan/done/phase-13j-exceptions.md)
      - [ ] pr1 and pr2 entries with descriptors (Arm's compilers' cleanups, catch
            clauses and specifications) fail every request but a backtrace's; GCC and
            Clang never emit them.
      - [x] GCC's Arm backend drops the callee-saved saves of a `noreturn` `nothrow`... (done: plan/done/phase-13j-exceptions.md)
            - [ ] Whether the same holds of GCC's other targets (x86_64, AArch64,
                  RISC-V): not probed.
- [ ] E6. Runtime tests on all five no-OS presets:
      - [x] The GCC Arm noreturn-nothrow... (done: plan/done/phase-13j-exceptions.md)
      - [x] (Needs 13h's image-handler hook first, for SysTick.) A Cortex-M backtrace... (done: plan/done/phase-13j-exceptions.md)
            - [ ] The PSP, extended-frame and alignment-word paths are tested on the host
                  only: no image runs on the process stack or with the FPU stacking.
            - [ ] An interrupt that lands in a prologue or epilogue unwinds by the
                  function's body instructions, so its callers may be wrong (Known
                  hazards).
      - [x] a riscv32 case in `unwind_frames`... (done: plan/done/phase-13j-exceptions.md)
      - [x] a `ci.sh deps` step that every... (done: plan/done/phase-13j-exceptions.md)
      - [x] the per-core cxxabi state (about 800 B, times `VTR_MAX_CORES`) in a... (done: plan/done/phase-13j-exceptions.md)
            - [ ] A state's `core` is now set by its core on first use, and no image
                  throws on a core other than 0, so nothing tests the index on a
                  secondary core (the cross-core check is tested on the host,
                  `cxxabi_runtime_test`).
      - [x] nested throws, pool exhaustion and a frame with no table, on all five... (done: plan/done/phase-13j-exceptions.md)
            - [ ] "Both sides": the item does not say which two; read as the throw and
                  the catch, each case throws and catches in the same image. If it
                  means a throw from hosted and no-OS code into one test, it is open.
            - [x] (Needs 13h's image-handler hook first.) An ISR frame on every... (done: plan/done/phase-13j-exceptions.md)
                  - [ ] On DWARF targets the walk does not reach the interrupted code:
                        the entry stubs have no CFI (`unwind_exempt.json`).
      - [x] fuzz targets for the CFI and LSDA... (done: plan/done/phase-13j-exceptions.md)
      - [x] `-fno-exceptions` and `-fno-rtti` removed from `vtr_profile`, every footprint gate... (done: plan/done/phase-13j-exceptions.md)
            - [ ] The M1 images grow 6.5 to 8.6% (`web_app_kernel` 1.4%) with nothing
                  thrown yet; most of it is the unwinder a cleanup pad's `_Unwind_Resume`
                  links. E7 and E10 measure again once coroutines propagate.
- [x] E7. `task`, `task_scope` and the executors: propagation across `co_await`, the... (done: plan/done/phase-13j-exceptions.md)
      - [x] The executor loop is `noexcept`... (done: plan/done/phase-13j-exceptions.md)
      - [x] `task<T>` keeps what its body... (done: plan/done/phase-13j-exceptions.md)
      - [x] The measurement: `research/cxx-exceptions-rtti-noos/e7-image-sizes.md`... (done: plan/done/phase-13j-exceptions.md)
      - [x] Clang no longer elides an awaited... (done: plan/done/phase-13j-exceptions.md)
      - [x] Not the elision attribute, nor... (done: plan/done/phase-13j-exceptions.md)
      - [ ] A Clang 20 -O2 miscompile found by the exception-traces research (2026-12-14):
            with a task runner inlined into `main`, the elided root frame's address is
            queued but the ramp never runs (no resume or destroy pointer stored), and the
            first `resume()` jumps through stale stack. Not UB (the frame escapes to a
            global read while `main`'s frame lives); not at -O1, under GCC 14, or with a
            noinline runner. Probe: `research/exception-traces/async_trace_probe.cpp`
            (its noinline runner is the workaround). `exec::run` has the same shape: add a
            linux-clang test that inlines `exec::run` of a task holding a `try` block,
            reduce the probe (install cvise under the user directory), and keep the
            workaround (a noinline runner) wherever a test proves a runner is affected.
            Filing the reduction as an LLVM bug report is outward-facing and waits for the
            owner's go-ahead (a bug report, not a feature proposal; "Compilers as they
            are" in `plan/rules.md`). No vtr runner is known affected: the linux-clang
            tests pass.
      - [ ] Rerun the elision A/B (`coro_bench`, `http_pipeline_bench`) on a quiet
            machine: the coro README's numbers were taken at load 1.14 to 1.59, the lock
            at `--max-load 1.3`. The binaries are rebuilt from `9ceffe29` (before) and
            this item's merge (after).
      - [ ] With every awaited call elided, Clang places a handler's frame (and a test
            handler's buffer) inside the http connection's outermost frame for the
            connection's life, and a component's `run` awaited at once takes no frame
            from its `Frames` allocator: the per-component frame budgets of decision 0040
            now hold only under GCC. Decide whether frame pools should be sized from the
            composition's outermost frames (the M1 twins' `fallbacks()` still read 0),
            and whether a test that checks frame routing should start the component
            spawned so Clang has a frame to route. The elision self-review's answer
            (2026-12-14), to carry out: pools are sized from each spawned root's frame
            (a connection, a client's `run`), with per-root `frames.py` budgets for the
            compositions (`serve_connection`, `app::run`) on both compilers; decision
            0040 gains a sentence that under Clang an awaited coroutine's frame is its
            caller's, so a composition's allocator governs only the roots it spawns;
            `when_all_child` gets an allocator route (its frames always come from the
            default pool); the dhcp, dhcp6, ntp and http routing tests start their
            component spawned when each is next opened.
      - [x] `when_all(io::cancel_source&, tasks...)` in the executor (beside `when_any`)... (done: plan/done/phase-13j-exceptions.md)
      - [ ] The benchmarks are provisional (load 1.6 to 2.0, the lock at `--max-load
            2.0`), and `tools/perf/ab.py`'s end-to-end web-app comparison was not run:
            both need a quiet machine.
      - [ ] `std::rethrow_exception` always takes a dependent slot, so a rethrow through
            an await holds two of the four slots: three exceptions held across
            suspensions make the next propagation panic. Rethrowing the primary record
            when the promise holds its only reference would halve that (`cxxabi`).
            Looked at with the elision work, not done: in `std_exceptions.cpp`'s
            `rethrow_exception`, `primary->references == 1` alone shows the
            `exception_ptr` is the only holder (a throw in flight, a handler or a
            dependent each hold one), so the primary could be raised itself after an
            `add_ref` (the throw's reference, as `prepare_throw` gives) and
            `++state.uncaught`, with its unwind header's cleanup reset. It changes the
            slot counts `coro_exceptions_qemu` asserts (the chain's peak 2 to 1, held
            four to three) and the exhaustion image's case (it needs a fourth holder),
            and the pool sizing text in decision 0096 and the coro README.
      - [ ] `web_app_uefi_tls` links the unwinder without propagation:
            `tls::server`'s `answer` and `finish` and `tls::detail::core::set_write_key`
            throw `std::bad_variant_access` (a `std::get` or `std::visit`), a
            standard-library throw item 11 keeps out of library code (E9's security
            sub-item).
- [ ] Coroutine frames, two defects found with `coro`'s usage guide (12l):
  - [x] when_all frees the wrappers already made, and their tasks, when the frame of a later one is refused: (done: plan/done/phase-13j-exceptions.md)
  - [x] dns::connector's racing connect ends the race and throws out_of_space when a lookup's or an... (done: plan/done/phase-13j-exceptions.md)
  - [x] A scope that a throw can leave: (done: plan/done/phase-13j-exceptions.md)
  - [x] An object passed after std::allocator_arg, or returned by coroutine_frame_allocator(), that is... (done: plan/done/phase-13j-exceptions.md)
- [ ] Logical stack traces, T1 to T10 (the owner, 2026-12-14: a trace for every throw
      that shows the `co_await` chain, through coroutines, with nothing at throw or call
      sites, and an exception model that is the best available). Research:
      `research/exception-traces.md`; decision 0107, which amends decision 0096 items 5,
      11 and 16. They build on 12d's error page and decision 0105's capture at
      `__cxa_throw`, run in the priority lane after 12d's (a), and may run beside E8. T1
      and T2 come first (12d's (b) needs them). The owner (2026-12-14): no compiler is
      patched and no feature is proposed to a compiler project; the design works with
      the compilers as they are. The research's two compiler-side ideas (Swift-style
      frame records, propagation without a rethrow per frame) are therefore out of
      scope, and decision 0096 item 5's rethrow per frame stays, its cost measured in
      E11.
      - [x] T4. Linux capture by interposition (0107 item 7): (done: plan/done/phase-13j-exceptions.md)
        - [x] The new component's adversarial review (the adversarial-review skill): (done: plan/done/phase-13j-exceptions.md)
          - [x] TTL-1: every thread's throw goes through the capture's one four-slot ring, written without a... (done: plan/done/phase-13j-exceptions.md)
            - [ ] The eight-thread case has not run under linux-tsan.
      - [ ] T5. A per-core base register for multicore images: one instruction to a
            per-core variable (`gs` on x86-64, `tpidr_el1` on AArch64, `tp` on RV32),
            set by each core's start in `hal`, used by T3's current frame and available
            to `cxxabi`'s and the pool's per-core state. Done when T3's cost on
            kvm-x86_64 (multicore) is within one instruction per await of
            kvm-x86_64-1core's, measured.
      - [ ] T7. Joins keep what they drop (0107 item 11): `when_all`, `exec::when_all`
            and `task_scope` keep each failure they drop (type name, code, domain, and
            its trace copied out of its record) as values in a bounded list the first
            exception's record points to ("also failed"), so the slot pool is not held.
            Done when a test with three failing children shows the first's trace and
            two "also failed" entries, and `coro_exceptions_qemu`'s slot counts are
            unchanged.
      - [ ] T8. An origin across cores (0107 item 11): a cross-core completion's value
            carries an origin token (core, record sequence); the requester's raise
            links it as a cause, printed while the remote record lives and as "gone"
            after. Done when a multicore kvm-x86_64 test shows a failure on core 1
            named in the trace of the exception core 0 raised for it.
      - [ ] T10. Debugger commands (0107 item 9): `vtr-bt` for gdb and lldb, printing
            the async chain from the current frame (T3) or from a coroutine handle,
            reading only the header layout of T1. Done when a scripted gdb session
            prints a parked chain on Linux (GCC and Clang) and through QEMU's gdbstub
            on one kvm-x86_64 image, and the commands are in `tools/README.md`.
- [ ] E8. The I/O concepts and contract suites (stream, datagram, packet, block, clock,
      memory provider) redesigned around decision 4. All three implementations of each
      (Linux, no-OS, simulated) pass the new suites.
      - [x] vtr/core/failure.hpp in core: (done: plan/done/phase-13j-exceptions.md)
      - [x] http's handler boundary (decision 0096 item 19: the 500, the aborted stream, handler_failures... (done: plan/done/phase-13j-exceptions.md)
            - [ ] Item 19's third row (the body reader or response writer itself throwing
                  `connection_failure` or `io_failure`): they return values until E9
                  converts http, so there is no throw to classify yet.
            - [ ] `converted_of`, mirrored in `examples/https/https_app.hpp` and
                  `examples/web-app/https.hpp`, moves into async-io's `legacy.hpp` as
                  `io::converted_t` (the inverse of `legacy_stream`; it goes when
                  `legacy.hpp` goes), at the start of E9's http item (the tls_stream
                  self-review, 2026-12-14).
      - [x] Whether io::byte_stream gains an abort operation (TCP RST) for item 19's aborted stream. (done: plan/done/phase-13j-exceptions.md)
            - [x] tls_stream forwards abort() to its transport (no close_notify, no alert), and... (done: plan/done/phase-13j-exceptions.md)
                - [ ] No HTTPS test drives http's handler boundary to the abort (a
                      streaming handler throwing after its head, over TLS): the web-app's
                      HTTPS twin or E9's http item.
      - [x] A new .claude/rules/errors.md, loaded with .hpp and .cpp files: (done: plan/done/phase-13j-exceptions.md)
            - [ ] `tools/interim.py E8` still lists five sentences that wait on E9 or
                  13i: decisions 0097 and 0098, `hal/designware/README.md`,
                  `hal/rp1/README.md` and `plan/rules.md`'s configuration-validation
                  line; each goes when its library converts.
      - [ ] The redesign itself (this item's first line): what it needs is a per-concept
            pass deciding, under item 4, which operations throw (open, bind, a device's
            start, a block device's write) and which stay values (`read`, `write`,
            `receive` completions, `try_*`, cancellation), then `io::result` and
            `io::completion` reshaped to match, every contract suite's cases rewritten
            to expect the kinds, and the three implementations of each concept changed
            together; none of it is started here. The split (the E8 boundary
            self-review, about five to seven worker sessions): first one worker on
            `core` and `async-io` (the item-4 choices written into each concept's
            comment, `io::result` and `io::completion` reshaped, the contract suites
            rewritten against the simulated implementations); then one worker per
            family in parallel (streams, then datagrams, as both touch netstack and
            uring; packet devices; block devices; clock and memory provider). Callers
            (dhcp, dns, mdns, http, the compositions) are E9's layers, not E8's.
            - [x] The first step, core and async-io: (done: plan/done/phase-13j-exceptions.md)
            - [ ] Streams (one worker; before datagrams, both touch netstack and uring):
                  netstack's `tcp_stream`, `tcp6_stream` and listeners
                  (`libraries/net/netstack/src/stack_streams.cpp`, `stack.hpp`),
                  io_uring's `tcp_stream` and `tcp_listener` (`hal/linux/uring/src/net.cpp`,
                  `net.hpp`), `tls_stream` (`libraries/security/tls-stream`), the PL011
                  stream (`hal/arm/include/vtr/arm/pl011_stream.hpp`), and the doubles
                  `testing/scripted_stream.hpp` and `testing/failing.hpp` (throws
                  `io_failure`; the "failure is not a timeout" tests count attempts
                  through a catching loop). Each fixture gains `throws_failures` and
                  `buffers_free()` (`netstack_test`, `uring_test`, `arm_test`,
                  `tls_stream_test`); the stream and socket source suites
                  (`stream_source_contract.hpp`, `socket_source_contract.hpp`) get their
                  converted branches (connect's `connection_refused` throws
                  `connection_failure`; accept per `is_accept_outcome`). The callers of
                  these streams are not converted (E9), so each needs the old form at
                  its instantiation: a generic adapter in `async-io`
                  (`io::legacy_stream<S>`, catching at `await_resume` and returning the
                  code with an empty lease) or the callers converted with it; decide
                  first, and list the instantiation sites (http, http2, tls-stream,
                  dns, the web-app compositions). Then `sim::legacy::stream` and
                  `legacy::make_stream_pair` go once http, http2 and tls-stream's tests
                  use the converted stream, with `byte_stream`'s `io::result<void>`
                  `shutdown_write()` and `converted_stream`.
                - [x] Decided: a generic adapter, not converted callers. (done: plan/done/phase-13j-exceptions.md)
                - [x] The doubles: failing.hpp's stream and listener throw (a catching retry loop suspends once per... (done: plan/done/phase-13j-exceptions.md)
                - [x] netstack: tcp_stream, tcp6_stream, listeners and connects throw (README, Errors); netstack_test... (done: plan/done/phase-13j-exceptions.md)
                - [x] io_uring: tcp_stream, tcp_listener::listen and connect throw (README, Errors); a read into a... (done: plan/done/phase-13j-exceptions.md)
                    - [ ] A send that a requested cancel cuts short is `canceled`
                          (`op_payload::cancel_asked`), but no test makes the kernel cut
                          it short every time: `uring_test`'s zero-copy cancel case hits
                          it only under load, and its mutation survives on a quiet
                          machine (`tests/mutations.json`). Needs a case that forces a
                          partial send before the cancel.
                - [x] The PL011 stream throws (hal/arm README, Errors); arm_test's fixture declares throws_failures... (done: plan/done/phase-13j-exceptions.md)
                - [x] tls_stream converted (decided by Claude, 2026-12-14, from the Streams self-review: a worker of... (done: plan/done/phase-13j-exceptions.md)
                    - [ ] The transport's detail (its domain) is not kept across the
                          boundary: only the code is thrown again.
                - [ ] `sim::legacy::stream`, `legacy::make_stream_pair`, `byte_stream`'s
                      `io::result<void>` `shutdown_write()` and `converted_stream` stay:
                      http's and http2's tests still use the old form through the
                      adapter (E9); tls-stream's no longer do.
                - [x] socket_source_contract.hpp's converted branch: (done: plan/done/phase-13j-exceptions.md)
            - [x] Datagrams: netstack's udp_socket and udp6_socket, io_uring's udp_socket (bind throws; ICMP codes... (done: plan/done/phase-13j-exceptions.md)
                - [ ] `sim::legacy::datagram_socket` stays (now over the adapter): ntp's
                      and quic's tests still use it (E9's net item).
                - [ ] `udp6_socket` has no connect, so it never reports a refusal on a
                      receive or send (only `take_error()`); a `udp6_connect` would
                      bring it level with IPv4.
                - [ ] io_uring's unconnected socket hears of ICMP errors only with
                      `IP_RECVERR`, which `udp_options` does not offer; a caller sets it
                      through `fd()` (as the test does).
            - [x] Packet devices: (done: plan/done/phase-13j-exceptions.md)
                - [ ] Each driver's `init`/`start` still returns `io::result` codes (the
                      control path): convert with the drivers' E9 item.
                - [ ] Receive-side 802.1Q sizing: virtio-net's receive buffers and
                      LAN95xx's receive filter take 1514 bytes, so a tagged frame of the
                      MTU is dropped on receive; USB ECM refuses tagged frames of the
                      MTU on send (wMaxSegmentSize 1514, the contract's
                      `refuses_vlan_tag`).
                - [ ] e1000 notices a removed device only at `link_changed()` (STATUS
                      all ones); a pending receive on a removed device waits for it.
                - [ ] The segmenting TAP's packet contract skips `tagged_frame` (its
                      capture reads the kernel's virtio_net_hdr socket without the
                      VLAN auxdata the plain TAP's uses).
                - [ ] The demos' device failures (a failed GEM, a detached USB
                      function) cannot be caused on QEMU: the catches' failure paths
                      run there only for refusals and `closed`. The hal tests'
                      `fail_device()` cases cover the devices' throws.
                - [ ] The simulated `packet_port` has no `closed` state, so the twin's
                      receive loops end on `closed` (`ends_receive_loop`) by code only;
                      no test reaches it.
                - [ ] The drivers' own examples and benchmarks call `receive` and
                      `try_transmit` without a catch (a model's failure would panic
                      them; none injects one): `hal/cadence` (`gem_bench`), `hal/e1000`
                      (`e1000_bench`), `hal/lan95xx` (`lan95xx_bench`), `hal/virtio`
                      (`virtio_first`, `virtio_bench`), `hal/xhci` (`xhci_stick`).
                      An example shows the catch the README's Errors asks for; the
                      examples of the guides of `cadence`, `dwc2`, `e1000` and
                      `lan95xx` do.
                      - `platforms/aarch64-kernel/demo/gem_demo.cpp`,
                        `usb_demo.cpp`, `xhci_demo.cpp`: catch `vtr::failure` around
                        each `receive` and `try_transmit`, print the kind and code, and
                        end the demo as failed (the QEMU test's expected line missing),
                        as a returned code does today.
                      - `examples/web-app/sim/host.hpp` (`try_transmit` of the simulated
                        host's port) and `examples/web-app/sim/peers.cpp` (a peer's
                        `try_transmit` and its receive loop): a send's failure is a
                        dropped frame, counted; the receive loop ends on
                        `state_conflict` (`closed`) and counts and suspends before it
                        retries any other failure.
                      - `examples/multiqueue-http/sim.cpp` (`distribute`: the NIC's
                        receive and each guest feed's `try_transmit`): a failed feed
                        drops the frame; a failed receive ends the distributor, as a
                        code does today.
                      - `tests/interoperability/tcp_differential.cpp` (`capture`'s
                        receive, `native_target::send`'s `try_transmit`): end the
                        capture on a thrown failure and record it, so the comparison
                        fails with the kind instead of a panic; a refused send is a
                        dropped frame.
            - [x] The bodies of hal/nvme's nvme.hpp, hal/virtio's blk.hpp and libraries/storage/sd's card.hpp move... (done: plan/done/phase-13j-exceptions.md)
            - [x] Block devices: (done: plan/done/phase-13j-exceptions.md)
                - [ ] Opening stays a value until E9: `virtio::blk_device::init`,
                      `nvme::device::init` (`std::expected`), `sd::card::init`
                      (`io::result`).
                - [ ] `uring_block_test`'s fixture has no `fail_device()` (truncating the
                      file fails reads but a write extends it), so `failed_device_throws`
                      does not run there; its short read and `RLIMIT_FSIZE` cases cover
                      the thrown `io_failure`. The storage demo's fixture has none either.
                - [ ] The legacy adapter gives a pooled lease back empty after a failure
                      (the converted operation released it), as the stream adapters do; a
                      legacy caller that reuses a pooled lease after a failure acquires
                      again.
                - [ ] The SD card's write protection (the CSD's PERM/TMP_WRITE_PROTECT,
                      a slot's switch) is not reflected in the geometry: a write to a
                      protected card fails with the status bit as `io_failure`, not
                      `read_only`.
                - [ ] fat, exfat and partition still take the old form through the
                      aliases (E9's storage item removes the aliases with them).
            - [x] Clock and memory provider: (done: plan/done/phase-13j-exceptions.md)
                - [ ] A provider's `bad_size` and `bad_alignment` (arguments it refuses)
                      stay values beside `out_of_memory`; item 4 would make them
                      `invalid_argument`. Every caller of `allocate` handles the empty
                      form, so this is E9's, with the provider's callers.
            - [ ] Order (the core step's self-review, 2026-12-14): Streams first (about two
                  sessions), with Packet devices or Block devices beside it; Datagrams
                  after Streams; Clock and memory provider last, removing the suites'
                  unconverted branches, `converted_fixture` and `byte_stream`'s
                  `io::result<void>` form in one sweep. Each `sim::legacy` adapter goes
                  with its own family, never in a late sweep. For Packet and Block devices
                  (the Datagrams self-review, 2026-12-14): write the contract's outcome case
                  and each fixture's hook first and run it red against every fixture; one
                  `is_<family>_outcome` predicate in async-io, applied through
                  `raise_failures` in the awaiter's `await_resume`, never in a completion
                  callback; a `legacy.hpp` of aliases per library; no adapter that silently
                  inherits a throwing member; mutation specs after the last format and lint
                  pass; converting `close()` audits every detached task awaiting the object
                  (fuzzers, benchmarks, compositions included); `kvm-x86_64-1core` in the
                  build-tests, as these families link into images.
                - [x] The sweep, where no caller needs the old form: (done: plan/done/phase-13j-exceptions.md)
                - [ ] `byte_stream`'s `io::result<void>` `shutdown_write()` and the
                      `converted_stream` concept that refuses it stay: `io::legacy_stream`
                      gives that form, and its callers are E9's. They, through
                      `legacy_stream`, `legacy_listener`, `legacy_stream_source`,
                      `sim::legacy::stream` or `net::legacy::tcp_*`: `http`'s tests
                      (`http_test`, `http_client_test`, `http_entries_test`,
                      `http_failure_test`, `http_pipeline_test`, `http_fixture.hpp`),
                      `pipeline_fuzz` and `pipeline_client`; `http2_adapter_test`;
                      `web`'s `web_error_test`, `web_fetch_test`, `web_serve_test`;
                      `dns`'s `resolver.hpp`, `dns_test`, `dns_connect_test`;
                      `tls_stream_test`; `platforms/web-host` (common, linux, sim and
                      uefi hosts); `tests/freestanding/http_exceptions.cpp`,
                      `tests/integration/http_failure_test.cpp`; the examples
                      `web-app` (images and `sim/`), `hello-web/sim`, `https`,
                      `hosted-http-client`, `multicore-http`, `multiqueue-http`,
                      `reverse-proxy`. `scripted_stream.hpp` and `stream_util.hpp`
                      serve both forms. Removing the form goes with the last of them.
            - [ ] An adversarial review of the per-concept choices once Streams lands,
                  testing at least: a read pending at a stream's own `close()` throwing
                  `state_conflict` (one exception per orderly shutdown with a separate
                  reader); accept keeping `closed` a value while streams throw it (R3
                  and item 4.2); a reset flood against the four exception slots per core
                  at http's handler boundary, measured; `network_unreachable` a value for
                  datagrams; no implementation reporting a full device as
                  `no_buffer_space` (a retry spin on exhaustion it cannot wait out);
                  `raise_failure(canceled)` mapping to `state_conflict` rather than a
                  panic.
- [ ] D23 (phase 13j's first boundary): `noexcept` checks for callbacks and handlers, with
      `static_assert(std::is_nothrow_invocable_v<...>)` in the concepts that accept them,
      in `io`, `executor`, `timer`, `http` and `http2`.
- [ ] E9. Library conversion, by layer, each with its gates, CHANGELOG and benchmarks
      before and after:
      - [ ] core and io
      - [ ] storage (`fat`, `exfat`, block devices, partitions) and the devicetree
      - [ ] security (TLS handshake, x509)
      - [ ] net (transport and application protocols; line-rate input stays values per
            decision 4). Order by legacy datagram uses (the Datagrams self-review,
            2026-12-14): dns (1), dhcp6 (2), dhcp's client (3; its server is converted),
            then ntp and quic (which retires `sim::legacy::datagram_socket`), mdns (35)
            last; the web app follows; multiqueue-http and sntp-tool only swap aliases.
      - [ ] http, http2, http3 and HPACK
      - [ ] time, media and platform
      - [ ] hal drivers (completion paths stay `noexcept`)
- [ ] E10. Compositions and twins: every board image, the web-app builds and their
      simulated twins pass the outer tier with exceptions on.
- [ ] E11. The measured result recorded in the research: sizes, benchmarks and fuzz
      rates for every converted library, and every path flattened under decision 5;
      and the cost of decision 0107's traces in the M1 compositions, with the full tier
      on and off and with and without the capture (so the model's whole price is in one
      place, 2026-12-14).

D23 (`noexcept` checks; moved here from 13h on 2026-12-14) lands first and is this phase's
first boundary.
