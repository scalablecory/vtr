# Phase 13j: designing vtr around C++ exceptions, with RTTI

vtr moves from error values everywhere to C++ exceptions as its error mechanism, with
RTTI, in every build: hosted, freestanding and simulated. Exceptions are not an opt-in mode. Each API is
designed around them, and error values remain only where this phase's taxonomy says an
error value is the right design. The owner's direction (2026-12-13): the whole library
uses exceptions, appropriately, and the phase is done before any hardware work (phase
15). It is part of M5; E1 to E8 run in the priority lane right after 13h, before 12d's
`web` (`PLAN.md`, the owner's priority for the minimal API), so that 13i, 12d and later work
is written exception-first rather than converted.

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
   concepts that accept them (13h's D23). An exception escaping a detached task is a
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
- [x] E1. Decision record: decisions 1 to 8, superseding decision 0004 (the next free
      number; `- Governs:` the new directories). It includes the API conventions: how a
      throwing function is named and documented, which types it throws, and what a
      README's "Ownership" section says about exception safety (basic or strong, per
      operation). The rule edits of decision 7 land in the same commit. It also decides
      the handler exception boundary for 12d's `web`: what the router does with a
      thrown exception, and whether a `web::http_error` exists
      (`research/web-minimal-api.md`, section 4). Evidence: decision 0096 (items 1 to 8
      the phase's decisions, 9 to 18 the conventions, 19 to 21 the handler boundary and
      the arena, 22 the transition); the rule edits in `CLAUDE.md`, `plan/rules.md`,
      `.claude/rules/code.md`, `.claude/README.md`, the `new-library` skill,
      `design/requirements.md` REQ-S5 and `ARCHITECTURE.md`.
- [x] E2. Build: presets and linker scripts that keep `.eh_frame`/`.ARM.exidx`, and a
      post-link check that every function in a no-OS image has an unwind entry.
      Evidence: the freestanding toolchain files build `-funwind-tables` and link
      `--eh-frame-hdr` (RV32 now links with ld.lld-20; Cortex-M with
      `--no-merge-exidx-entries`); the linker scripts keep the sections;
      `tools/footprint/unwind_check.py` runs as `<image>_unwind_tables` for every UEFI,
      MCU and kernel image (exemptions in `tools/footprint/unwind_exempt.json`, decision
      0096 item 6), with `tools/tests/test_unwind_check.py` and 14 of 14 mutations
      killed (`tools/tests/unwind_check_mutations.json`); sizes before and after per
      image in `research/cxx-exceptions-rtti-noos/unwind-table-sizes.md`.
- [x] E3. The DWARF unwinder (CFI parser and row interpreter, `.eh_frame_hdr` search,
      two-phase raise and resume): x86-64 first, then AArch64 and RV32.
      Evidence: `libraries/core/unwind` (portable, bounded parser and interpreter, the
      `_Unwind_*` level I ABI in `src/abi.cpp`), register capture and restore in
      `hal/{x86_64,aarch64,riscv}/src/unwind_registers.cpp`; hand-written CFI in the five
      `unwind_*_test` binaries, compiler tables in `x86_64_unwind_frames_test` (hosted)
      and the `unwind_cfi_fuzz` seeds; real frames, raise, forced unwind and resume in
      `unwind_frames_qemu` on kvm-x86_64, qemu-aarch64, qemu-aarch64-kernel and
      qemu-riscv32; `check.py gate unwind`; mutations in
      `libraries/core/unwind/tests/mutations.json` (54 of 55 killed, the survivor
      recorded in the README).
      - [ ] Adversarial review of `libraries/core/unwind` and the three register files
            (the `adversarial-review` skill): not run.
      - [ ] `unwind_bench` numbers in the README: the measurement lock refused a run
            (machine not quiet).
- [x] E4. The personality routine, LSDA parser, `__cxa_*` layer, per-core pool and caught
      stack. Evidence: `libraries/core/cxxabi` (`lsda.hpp`, `personality.hpp`,
      `runtime.hpp`, `src/abi.cpp`, `src/personality.cpp`); host tests
      `cxxabi_lsda_test`, `cxxabi_personality_test`, `cxxabi_runtime_test`;
      `unwind_frames_qemu` throws and catches C++ exceptions (by type, by base, catch-all,
      rethrow, nested try, a cleanup-only frame, `exception_ptr`, a forced unwind through
      catch (...)) and `unwind_frames_terminate_qemu`, `unwind_frames_exhaust_qemu` end in
      their panics, on kvm-x86_64, qemu-aarch64, qemu-aarch64-kernel and qemu-riscv32;
      `cxxabi_lsda_fuzz`; mutations in `libraries/core/cxxabi/tests/mutations.json`. The
      rest of RTTI is E4b's.
      - [x] Non-atomic `exception_ptr` counts, with no `exception_ptr` crossing cores
            (R6): `record::references` is a plain integer; a copy, release or rethrow on
            another core panics (`cxxabi_runtime_test`, "a record of another core is
            refused").
      - [x] libstdc++'s `std::__throw_*` helpers (R8): in a `-ffreestanding` build the
            libstdc++ 13, 14 and 15 headers define them inline as `std::__terminate()`, so
            nothing refers to them out of line; the runtime supplies what the headers'
            throwing paths do need (`std::exception`'s and `std::bad_alloc`'s members and
            type-infos, `src/std_exceptions.cpp`).
      - [x] A lint rule against `.value()` in library code (R8): `value-call` in
            `tools/lint/source_lint.py`, tests in `tools/tests/test_source_lint.py`.
      - [ ] The `value-call` backlog in `tools/lint/ratchet.json` (`tools/lint/backlog.py
            value-call` counts it): calls of project accessors named `value()` (buffer,
            sync, gpio, bcm2835, rp1) to rename or exempt, and the
            `std::expected::value()` in `hal/rp2350/include/vtr/rp2350/clocks.hpp` (E9).
      - [ ] Adversarial review of `libraries/core/cxxabi` (the `adversarial-review`
            skill): not run.
      - [ ] `cxxabi_bench` numbers in the README: no quiet machine yet.
      - [x] Type-info comparison by name for two non-merged copies (a type-info emitted
            in two objects that the linker did not merge). Evidence: E6's unmerged-name
            case in `unwind_frames_qemu` kills the mutation.
      - [x] From the E2/E3 self-review: the resume reads its context block after
            switching sp to the target, so an interrupt on the same stack in that window
            can overwrite it (2 reads on x86 and AArch64, about 30 on RV32). Load every
            register and the pc first, set sp last, then jump: x86 `jmp *%r11` (which also
            removes the write below the target sp), AArch64 `x16`/`x17`, RV32 `x30`/`x31`.
            A test that fails without the fix. Evidence: the three
            `hal/*/src/unwind_registers.cpp`; `x86_64_unwind_frames_test` ("restore
            writes nothing below the target stack pointer") and
            `tools/tests/test_unwind_restore.py` (the order on all three), mutations in
            `libraries/core/unwind/tests/mutations.json`.
      - [x] Phase 2 refuses to install a context that crosses an untracked register's
            saved rule (ms_abi's xmm6 to xmm15 today; RV32's fs0 to fs11 if F or D is
            ever enabled) with `fatal_phase2_error`; search and backtrace still pass
            over it. Evidence: `row::untracked_saved`, `cursor::crossed_untracked`;
            `unwind_raise_test` ("installing past a frame that saved an untracked
            register is fatal", raise and forced) and `unwind_rows_test`.
      - [x] The test personality and `__cxa_*` stubs in
            `tests/freestanding/unwind_frames.cpp` are deleted; the image runs on
            `cxxabi`.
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
- [x] E4b. RTTI in the no-OS runtime (`libraries/core/cxxabi`):
      - [x] the `__cxxabiv1` type-info classes, `__dynamic_cast` (including virtual and
            ambiguous bases) and `std::type_info`: `__vmi_class_type_info` through a
            bounded class-hierarchy walk (`src/class_walk.cpp`), the fundamental,
            pointer, pointer-to-member, function, enum and array type-infos and the
            fundamental type-info objects (`src/type_info.cpp`), `__cxa_bad_cast`,
            `__cxa_bad_typeid`; `std::type_info` comparison by merged names
            (`__GXX_MERGED_TYPEINFO_NAMES=1` in no-OS `vtr_profile`, no `strcmp`).
      - [x] handler matching through them: unambiguous public bases, and pointers with
            [except.handle]'s conversions (`src/pointer_type_info.cpp`); a thrown null
            pointer is caught (`begin_catch` returns `std::optional<void*>`).
      - [x] tests against the hosted ABI's results for the same hierarchies: the 91-case
            table of `vtr/cxxabi/testing/rtti_cases.hpp`, answered by libsupc++ in
            `cxxabi_rtti_test` and checked in as `rtti_expected.hpp`, which
            `unwind_frames_qemu` asserts on kvm-x86_64, qemu-aarch64, qemu-aarch64-kernel
            and qemu-riscv32; five fatal images for the walk's bounds; mutations in
            `libraries/core/cxxabi/tests/mutations.json`. Two cases where libsupc++
            departs from the standard are listed in `rtti_divergences`, and the runtime
            follows the standard there.
            - [x] The table on qemu-cortex-m, with E5's runtime: `unwind_frames_qemu` runs
                  the 91 cases there (0 differ), and the five fatal walk images end in
                  their panics.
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
      - [x] the size of type-info data in the M1 images recorded:
            `research/cxx-exceptions-rtti-noos/type-info-sizes.md` (kvm-x86_64
            `web_app_uefi` and qemu-aarch64-kernel `web_app_kernel` built with `-frtti`:
            0 bytes, as neither has a polymorphic class; E6 measures again with
            exceptions on).
- [x] E5. The EHABI unwinder and `__aeabi_unwind_cpp_pr0/1/2` for Cortex-M: in
      `libraries/core/unwind` under an architecture selection (`VTR_UNWIND_EHABI`:
      `ehabi.hpp`, `ehabi_instructions.hpp`, `ehabi_raise.hpp`, `src/ehabi_abi.cpp`), the
      register save and restore in `hal/cortex_m`; `cxxabi`'s `__gxx_personality_v0` takes
      the EHABI's state through `ehabi_actions` onto the one decision, with
      `__cxa_end_cleanup` and TARGET2 type entries. `unwind_frames_qemu` passes on
      qemu-cortex-m (backtrace, raise, forced unwind, end of stack, the C++ cases, the
      RTTI table) with its seven fatal images; host tests `unwind_ehabi_table_test` and
      `unwind_ehabi_raise_test`; `unwind_ehabi_fuzz` with seeds; mutations in both specs;
      the runtime's size in `research/cxx-exceptions-rtti-noos/ehabi-runtime-size.md`
      (10.2 KB of code, 13.0 KB of flash in all, 1.2 KB of RAM). A raise stops at an
      EXC_RETURN or FNC_RETURN; since E6 a backtrace crosses an EXC_RETURN (the unwind
      README's Known hazards).
      - [x] A backtrace from a real Cortex-M interrupt handler, ending at its EXC_RETURN,
            on qemu-cortex-m: superseded by E6's crossing. Evidence:
            `interrupt_hook_qemu` on qemu-cortex-m backtraces from a SysTick handler
            across the EXC_RETURN into the interrupted function and up to `app_main`.
      - [ ] pr1 and pr2 entries with descriptors (Arm's compilers' cleanups, catch
            clauses and specifications) fail every request but a backtrace's; GCC and
            Clang never emit them.
      - [x] GCC's Arm backend drops the callee-saved saves of a `noreturn` `nothrow`
            function (its "volatile" functions): the propagating entry points are no
            longer `noexcept`, and since E6 every file builds with exceptions. The check
            that a new such function on a throw path keeps its saves is E6's guard.
            - [ ] Whether the same holds of GCC's other targets (x86_64, AArch64,
                  RISC-V): not probed.
- [ ] E6. Runtime tests on all five no-OS presets:
      - [x] The GCC Arm noreturn-nothrow guard (the E5 self-review): a qemu-cortex-m build
            check that every propagating entry (`__cxa_throw`, `__cxa_rethrow`,
            `_Unwind_Resume`, `__cxa_end_cleanup`, `_Unwind_RaiseException`) that makes
            calls pushes some of r4 to r11 or lr, and a source_lint rule refusing
            `[[noreturn]]` with `noexcept` in `unwind` and `cxxabi` unless marked as not
            propagating. Evidence: `cortex_m_propagating_saves` runs
            `tools/footprint/propagating_saves.py` on `unwind_frames` (the five entries
            and `std::rethrow_exception`). Its criterion is stronger than the item's:
            a probe showed GCC's dropped saves still push lr and only skip r4, so it
            fails an entry that writes any of r4 to r11 without pushing it;
            `tools/tests/test_propagating_saves.py`, 9 of 9 mutations killed. The lint
            is `noreturn-nothrow` (`NOLINT(noreturn-nothrow)` on `__cxa_call_terminate`
            and `unhandled`); `tools/tests/test_source_lint.py`, `NoreturnNothrow`.
      - [x] (Needs 13h's image-handler hook first, for SysTick.) A Cortex-M backtrace
            continues past an EXC_RETURN frame through a
            `hal/cortex_m` hook (MSP or PSP from bit 2, basic or extended frame from bit 4,
            the xPSR bit 9 pad), tested with a SysTick or forced-UsageFault image; a throw
            still stops there, and FNC_RETURN stays a hard stop. Design: `engine::locate`
            returns a third answer for an
            EXC_RETURN, and `backtrace` alone asks a `Dispatch`-like policy
            (`hal/cortex_m`'s `vtr_cm_exception_frame(regs, exc_return)`) for the
            interrupted frame: the stacked r0 to r3, r12, lr, pc and xPSR read from the
            MSP (bit 2 clear) or PSP, sp past 8 words (bit 4 set) or 26 (an extended
            frame), plus 4 when xPSR bit 9 is set. The interrupted pc is not a return
            address, so its entry lookup uses pc, not pc - 1. `raise`, `cleanup` and
            `forced_walk` keep the stop. The image: `unwind_frames` routes SysTick to a
            handler that backtraces, and expects a frame of `app_main` past it.
            Evidence: `locate` answers a `position` (`entry`, `end`,
            `exception_return`); `backtrace` takes an `exception_frames` policy, and the
            decoder is portable (`unwind`'s `ehabi_exception.hpp`, `interrupted_frame`),
            with only the PSP read in `hal/cortex_m` (`vtr_unwind_process_stack`): the
            frame is plain memory, so no HAL hook is needed. It refuses DCRS or S clear
            and the reserved bit. `_Unwind_GetIPInfo` reports the interrupted pc as not a
            return address. The image is `interrupt_hook` (its own image, not
            `unwind_frames`): SysTick interrupts `wait_for_hook`, and the walk reaches it,
            found at the pc, then its caller. Host cases in `unwind_ehabi_raise_test`
            (crossing, refusal, FNC_RETURN, the bound, a raise and a forced unwind still
            stopping; the decoder's frame forms and refusals); 16 mutations in
            `libraries/core/unwind/tests/mutations.json`, all killed. Cost: +324 B on
            Cortex-M's `unwind_frames` (the backtrace's crossing), none elsewhere.
            - [ ] The PSP, extended-frame and alignment-word paths are tested on the host
                  only: no image runs on the process stack or with the FPU stacking.
            - [ ] An interrupt that lands in a prologue or epilogue unwinds by the
                  function's body instructions, so its callers may be wrong (Known
                  hazards).
      - [x] a riscv32 case in `unwind_frames` that feeds `lsda.hpp` the tables whose
            offsets wrap a 32-bit `size_t` and expects `truncated` (it kills E4's three
            surviving bound mutants), and a case that reaches the type-name comparison
            with two unmerged copies of a name. Evidence: `lsda_bounds_case` (an action,
            a type index and a specification offset that wrap; "unwind lsda bounds ok",
            on riscv32 and cortex-m with a 32-bit `size_t`) and `by_unmerged_name` (a
            `__class_type_info` over a copied name, thrown and caught) in
            `tests/freestanding/unwind_frames.cpp`; the four mutations in
            `libraries/core/cxxabi/tests/mutations.json` are killed.
      - [x] a `ci.sh deps` step that every no-OS compile command carries
            `__GXX_MERGED_TYPEINFO_NAMES=1`: a translation unit outside `vtr_profile` would
            get a second inline `type_info::operator==` that agrees only while names are
            merged (the E4b self-review). Evidence: `tools/check-deps/typeinfo_names.py`
            (every built no-OS tree's `compile_commands.json`; 520 commands in five
            trees), `tools/tests/test_typeinfo_names.py`, 6 of 6 mutations killed.
      - [x] the per-core cxxabi state (about 800 B, times `VTR_MAX_CORES`) in a
            footprint gate once exceptions are on. Evidence:
            `freestanding_link_probe_cxxabi_state` on the five no-OS presets
            (`footprint.py check --max-size`: cxxabi's `states` and `cleanups` within 896
            bytes times the toolchain's `VTR_ALLOC_MAX_CPUS`; measured 768 a core on
            64-bit, 656 on RV32, 884 on Cortex-M); a mutation of the budget in
            `libraries/core/cxxabi/tests/mutations.json`, and
            `tools/tests/footprint_mutations.json` (7 of 7 killed). The states are
            zero-initialized, so they sit in `.bss` (they were 12 KB of `.data` in the
            x86-64 images).
            - [ ] A state's `core` is now set by its core on first use, and no image
                  throws on a core other than 0, so nothing tests the index on a
                  secondary core (the cross-core check is tested on the host,
                  `cxxabi_runtime_test`).
      - [x] nested throws, pool exhaustion and a frame with no table, on all five
            presets. Evidence in `tests/freestanding/unwind_frames.cpp`: nested try
            blocks, a throw inside a handler (two exceptions held at once) and inside a
            destructor that a cleanup runs, caught there (`unwind_frames_qemu`);
            `unwind_frames_exhaust_qemu` (a fifth exception while four are held panics);
            a backtrace from below a frame built with no unwind table
            (`tests/freestanding/no_table.cpp`) ends at it, "unwind no table ok", and
            `unwind_frames_no_table_qemu` throws through it into `std::terminate`.
            - [ ] "Both sides": the item does not say which two; read as the throw and
                  the catch, each case throws and catches in the same image. If it
                  means a throw from hosted and no-OS code into one test, it is open.
            - [x] (Needs 13h's image-handler hook first.) An ISR frame on every
                  preset (a throw inside an interrupt handler
                  panics; a backtrace from one stops cleanly). Evidence:
                  `interrupt_hook_throw_qemu` on the five no-OS presets (the hook throws
                  through a `volatile` pointer; the `noexcept` hook's LSDA ends it in
                  `std::terminate`, status 35); `interrupt_hook_qemu` backtraces from the
                  hook: on x86-64 and AArch64 it ends cleanly at the entry stub (four
                  frames), on RV32 at the stack switch (three), on Cortex-M it crosses
                  the EXC_RETURN (the item above).
                  - [ ] On DWARF targets the walk does not reach the interrupted code:
                        the entry stubs have no CFI (`unwind_exempt.json`).
      - [x] fuzz targets for the CFI and LSDA parsers: `unwind_cfi_fuzz`,
            `cxxabi_lsda_fuzz` and `unwind_ehabi_fuzz` (E3, E4 and E5), each with seeds,
            replayed in ordinary builds.
      - [x] `-fno-exceptions` and `-fno-rtti` removed from `vtr_profile`, every footprint gate
            re-baselined, and the M1 sizes recorded. Evidence: `cmake/vtr.cmake` and the
            four freestanding toolchain files; every image links `unwind` and `cxxabi`
            (`cmake/vtr-native.cmake`'s `_vtr_image_deps`; Cortex-M's GNU ld links them in
            a group); `freestanding_link_probe_qemu` throws and catches `std::bad_alloc`
            on every no-OS preset; `unwind_frames_noexcept_qemu` (a throw out of a
            `noexcept` function ends in `std::terminate`). `ci.sh build-test` passes on
            linux-gcc and the five no-OS presets before and after, the M1 QEMU tests
            included; linux-clang builds. The footprint gates are symbol checks with no
            size baseline: every one passes unchanged. The sizes before and after, per
            image, and where the growth is (the unwinder that one `_Unwind_Resume` pad
            brings, 22 KB; 5 to 9% on the hosted programs):
            `research/cxx-exceptions-rtti-noos/e6-image-sizes.md`.
            - [ ] The M1 images grow 6.5 to 8.6% (`web_app_kernel` 1.4%) with nothing
                  thrown yet; most of it is the unwinder a cleanup pad's `_Unwind_Resume`
                  links. E7 and E10 measure again once coroutines propagate.
- [x] E7. `task`, `task_scope` and the executors: propagation across `co_await`, the
      detached-task panic, cancellation as a value. Tests, the coroutine-chain
      measurement on the M1 compositions, and benchmarks before and after.
      - [x] The executor loop is `noexcept` (`run`, `event_loop`, `drain`, the detached
            starters): the cleanup pad in `exec::run` that linked the unwinder is gone,
            19 to 21 KB per image before propagation; held by `static_assert`s in
            `executor_exception_test`. A `--forbid _Unwind_Resume` gate is not added:
            propagation links `_Unwind_Resume` on purpose.
      - [x] `task<T>` keeps what its body lets escape and its await rethrows it;
            `when_all` keeps the first child's and rethrows after all; `task_scope` keeps
            the first, cancels the others through its token, rethrows after joining all,
            counts later ones (`failures_dropped()`); a `when_any` entry that throws ends
            the race; a detached task's exception goes to `detached_hook::on_failure` or
            panics with the task's name and type (`spawn` and `start_detached` take a
            name; `run`'s is `exec::run`). Cancellation stays a value. A task's exception
            never crosses a core by construction; the runtime panics if one does.
            Evidence: the coro and executor READMEs' `### Errors`, decision 0096 items
            16 and the E7 consequence; `coro_exception_test` and
            `executor_exception_test` on linux-gcc, linux-clang and linux-asan;
            `coro_exceptions_qemu` (a chain of eight awaits with its pool counts,
            `when_all`, a scope with a throwing child, two held exceptions while a third
            propagates, cancellation) and its two fatal images (a spawned task's panic,
            the pool's exhaustion with three held) on all five no-OS presets; 15 of 15
            mutations killed (`libraries/core/coro/tests/mutations.json`, the executor's
            spec).
      - [x] The measurement: `research/cxx-exceptions-rtti-noos/e7-image-sizes.md` (the M1
            images before, with the `noexcept` loop, and after: +20 to +26 KB over E6,
            +40 KB on `web_app_kernel`) and the coro README's benchmarks (frame bytes,
            the chain with and without a throw, before and after).
      - [x] Clang no longer elides an awaited task's frame into a caller whose
            `unhandled_exception` returns (`research/cxx-exceptions-rtti-noos/halo_probe.cpp`):
            a child await went from 5.8 to 10.6 ns and `http_pipeline_bench` is 7 to 10%
            slower. Find a promise shape that keeps CoroElide, or flatten the hot paths
            (decision 0096 item 5). First try (the E7 self-review, probe only): Clang 20's
            `[[clang::coro_await_elidable]]` on `vtr::task` restored elision in the probe
            with storing promises on both sides (2 `operator new` calls, not 3). Check that
            every `co_await` of a task is immediate (`when_all`'s by-value children are the
            case to check), then re-measure `coro_bench`, `http_pipeline_bench` and
            `http_frames`. Landed: `task` and `when_all`'s awaiter are
            `VTR_CORO_AWAIT_ELIDABLE`, and `when_all`'s, `exec::when_all`'s and
            `when_any`'s children `VTR_CORO_AWAIT_ELIDABLE_ARGUMENT`. The precondition
            holds by the type: the attribute acts only on `co_await` of a prvalue call,
            whose temporary task owns the frame to the end of the full-expression; a
            stored task (`co_await std::move(t)`, `when_all_run`, `race_entry`) is not
            marked, and the argument attribute is only on functions whose callee frames
            end within the await. GCC ignores both (it never elides). Evidence:
            `coro_elide_test` and an `executor_exception_test` case count frames through
            `vtr/coro/testing/counting_frames.hpp` (0 per awaited child under Clang -O2,
            1 under GCC and -O0); five mutations killed on linux-clang (their spec
            entries carry `preset`, new in `mutate.py`). Images 2.4 to 6.3% smaller
            (`e7-image-sizes.md`, last section); the child await 10.3 to 7.2 ns and
            `http_pipeline_bench` 4 to 6% faster (coro README, provisional);
            `http_frames` budgets re-measured, with test handlers excluded
            (`frames.py`'s new `exclude`). dhcp, dhcp6, ntp and http tests that counted
            frames from their allocator expect none under Clang -O2.
      - [x] Not the elision attribute, nor `task`'s awaiter: the `https_h2_sim` upload
            case that failed under GCC 14 with `if (co_await handshake_ended(ts) &&
            conn.alpn() == "h2")` (E8) is a GCC 13 and 14 miscompile. A `&&`, `||`, `?:`
            or comma operand after a `co_await` has its class-type objects built before
            the await, even when short-circuited, and a loop condition awaits every
            operand (GCC's PR 101027). Repro without vtr headers, the scan of the tree
            and the sites: `research/gcc-coawait-operands.md`; the rule:
            `.claude/rules/code.md`. The sim keeps the await in a local.
        - [x] A check for the rule: `await-operand` in `tools/lint/source_lint.py`
              (`tools/check.py lint`, the edit hook, `ci.sh deps`), flagging an operand
              of `&&`, `||`, `?:` or a comma operator after a `co_await` in one
              full-expression, and a `co_await` beside `&&` or `||` in a loop condition.
              Its 15 sites in 9 files are a ratchet backlog, each with its reason in
              `research/gcc-coawait-operands.md`. Tests in `test_source_lint.py`
              (`AwaitOperand`); 16 mutations in `source_lint_mutations.json`, all killed.
        - [x] `libraries/net/http2/tests/http2_adapter_test.cpp`'s two loops awaited
              `flush` and `read_some` in their conditions, so under GCC they flushed and
              read after the condition was false. Both now await in the loop body.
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
      - [x] `when_all(io::cancel_source&, tasks...)` in the executor (beside `when_any`),
            canceling the other children on the first throw; `coro`'s `when_all` keeps
            them running because it can't see a cancel source. Before 12d's handlers fan
            out. Landed: `vtr/exec/when_all.hpp`; `executor_exception_test` (a throw
            cancels the sibling on the token, the one without it runs on, the join
            rethrows after the last; all returning requests nothing) on linux-gcc and
            linux-clang; `coro_exceptions_qemu`'s "coro join" case on the no-OS presets;
            mutations in the executor's `tests/mutations.json`.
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
      - [ ] T1. The async frame header and the boundary chain (0107 items 1 to 3):
            `coro`'s `async_frame`, the first base of every promise (`task`'s,
            `when_all`'s children, the detached starters', the executor's spawn wrappers',
            `web::handler_task`'s), its first member the continuation; `static_assert`s
            that a promise is at most 16-aligned and that a task's awaiter is an async
            frame (`sync_test`'s `manual` and `executor_test`'s promise converted); the
            frame named by its destroy pointer; the stored exception the header's second
            member, so the out-of-line function every `unhandled_exception` already calls
            with its address becomes an `extern "C"` function in `coro`'s library (`coro`
            is header-only today: it gains one source file) that
            `vtr::throw-trace-capture` wraps, and the wrap reaches the header by the
            member's offset and attaches the chain (up to `max_frames`) to the
            exception's record. Done when: `throw_trace_test` shows
            the chain through three awaits, a `when_all` and a `task_scope` on linux-gcc
            and linux-clang (elided there: `coro_elide_test`'s frame count is unchanged);
            `coro_exceptions_qemu` prints it on the five no-OS presets; a footprint
            check shows `coro`'s await and frame code identical to before for a program
            without the capture; the mutations killed (`coro`'s and throw-trace's
            `tests/mutations.json`).
      - [ ] T2. Records live as long as their exception (0107 item 6): in an image one
            record per exception slot per core, indexed by the slot `cxxabi` names for a
            thrown object (a dependent exception names its primary's); on Linux a bounded
            table whose entry a destructor trampoline, installed by the wrapped
            `__cxa_throw`, frees, overflowing to a counted "trace dropped". Done when a
            test holds four exceptions across eight more throws and each finds its own
            trace, on Linux and on the five no-OS presets, and 0105's "a record older
            than four throws is gone" is retired (its consequence and the throw-trace
            README).
      - [ ] T3. The full tier, `VTR_ASYNC_FRAMES` (0107 items 4 and 5): a build-wide
            option in `vtr_profile`; a per-core current frame (a global on single-core
            images, `thread_local` on Linux, `vtr_cpu_index()` on multicore images until
            T5); enter and leave per frame in the promise's `await_transform` and in
            `coro`'s own awaiters, the task passed through as
            `coro_await_elidable_argument`; each frame's `co_await` site from a noinline
            `await_suspend`; the capture at `__cxa_throw`, the panic handler and the
            terminate handler walk from the current frame. Done when: tests cover a
            throw caught where it was thrown, a coroutine resumed inline by another
            (an event's `set`), a panic's message, and an elided chain; off, a
            footprint gate shows `coro` and an M1 image byte-identical to a build
            without the option; on, `coro_bench`, `http_pipeline_bench` and
            `frames.py`'s budgets are recorded both ways. On in the Linux development
            presets (linux-gcc, linux-clang, the sanitizer presets), the simulated twins
            and the no-OS VM image presets (kvm-x86_64, kvm-x86_64-1core, qemu-aarch64,
            qemu-aarch64-kernel and the boards' images on them): the owner (2026-12-14)
            wants no-OS VM images to get the full exception experience. The
            microcontroller presets (qemu-cortex-m, qemu-riscv32) keep it off by default
            and may opt in per image, their flash and RAM measured both ways. The
            option stays selectable, so a build that turns it off pays nothing (the
            footprint gate above). On multicore VM images it needs T5's per-core base
            register to stay within its measured cost; until T5 it uses
            `vtr_cpu_index()`. Done also requires: `hello_web_qemu`'s page shows the
            full chain on kvm-x86_64 and qemu-aarch64, and a trace for an exception
            caught where it was thrown, printed by a QEMU test.
      - [ ] T4. Linux capture by interposition (0107 item 7): the capture target links
            an object defining `__cxa_throw` and `__cxa_allocate_exception` that call
            the library's through `dlsym(RTLD_NEXT)`, and drops `--wrap` and
            `-static-libstdc++` on Linux (images keep `--wrap`). Done when a test
            throws from inside libstdc++.so (`vector::at`) and finds its trace,
            hello_web's text loses the +225 KB `-static-libstdc++` brought (its
            footprint gate re-baselined), and decision 0105's item 5 text is superseded
            in 0107's acceptance.
      - [ ] T5. A per-core base register for multicore images: one instruction to a
            per-core variable (`gs` on x86-64, `tpidr_el1` on AArch64, `tp` on RV32),
            set by each core's start in `hal`, used by T3's current frame and available
            to `cxxabi`'s and the pool's per-core state. Done when T3's cost on
            kvm-x86_64 (multicore) is within one instruction per await of
            kvm-x86_64-1core's, measured.
      - [ ] T6. Causes (0107 item 8): `std::nested_exception` and
            `std::throw_with_nested` in `cxxabi` for images; the trace printer (the
            error page, the panic) walks the nest, each cause with its own machine and
            async trace under "caused by"; `.claude/rules/errors.md` says who may wrap
            (an application, a conversion boundary) and that library code does not (a
            nest holds a pool slot per level). Done when a test wraps twice and prints
            three traces on linux-gcc, linux-clang and the five no-OS presets.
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
      - [ ] T9. Names in images (0107 item 10): a build id in every image; an offline
            symbolizer in `tools/` (function and line from the image's ELF, from a
            page, a serial log or a panic); an embedded front-coded function table for
            an image that opts in (`TRACE_NAMES`), with a footprint gate on its size
            and on its absence where a build turns it off. 12d's (c) is its first user:
            hello_web's image embeds the table, so its QEMU error page names functions
            (the owner, 2026-12-14). Every no-OS VM image (x86-64 and AArch64) embeds it
            by default, so its panics, error pages and serial traces name functions with
            no tool (the owner: the full exception experience on VM images); the
            microcontroller images rely on the build id and the offline symbolizer unless
            one opts in. Done also requires a panic on kvm-x86_64 and qemu-aarch64 that
            names its frames, and each VM image's table size in its README.
      - [ ] T10. Debugger commands (0107 item 9): `vtr-bt` for gdb and lldb, printing
            the async chain from the current frame (T3) or from a coroutine handle,
            reading only the header layout of T1. Done when a scripted gdb session
            prints a parked chain on Linux (GCC and Clang) and through QEMU's gdbstub
            on one kvm-x86_64 image, and the commands are in `tools/README.md`.
- [ ] E8. The I/O concepts and contract suites (stream, datagram, packet, block, clock,
      memory provider) redesigned around decision 4. All three implementations of each
      (Linux, no-OS, simulated) pass the new suites.
      - [x] `vtr/core/failure.hpp` in `core`: `vtr::errc` (with `io::error` its
            alias), `error_domain`, `failure` and its eight kinds, `vtr::raise`
            (decision 0096 items 9 to 11, R1). Evidence: core's README `### Errors`;
            `core_failure_test` (every kind's shape at compile time, catch by kind, root
            and `std::exception`, code, domain, 16-bit detail, `what()`, `is()` across
            two domains) on linux-gcc and linux-clang; 8 of 8 mutations killed
            (`libraries/core/core/tests/mutations.json`).
      - [x] `http`'s handler boundary (decision 0096 item 19: the 500, the aborted
            stream, `handler_failures`, `on_failure`) and the arena order of item 21,
            tested both sides, before 12d's `web` starts. Evidence: http's README
            `### Handler failures` (the table); `http_failure_test` (buffered and
            streaming, before and after the head, a std and a non-std type, no
            `on_failure`, the body drained, `100 Continue` pending, a failed body, HTTP/1.0,
            a stream without `abort()`, a parser refusal staying a value) and
            `http_entries_test`'s arena-order case; `http_failure_integration_test` on the
            native stack over the simulator and on io_uring loopback (a 500 then the next
            request; a reset after the head); `http_exceptions_qemu` on the in-tree
            runtime (five connections failing at once: two pool slots in the catch, the
            pool empty after; a buffered failure takes one). Mutations in
            `libraries/net/http/tests/mutations.json`: 14 of 15 killed, one survivor
            recorded (a close the stream's destruction repeats).
            - [ ] Item 19's third row (the body reader or response writer itself throwing
                  `connection_failure` or `io_failure`): they return values until E9
                  converts http, so there is no throw to classify yet.
            - [ ] `converted_of`, mirrored in `examples/https/https_app.hpp` and
                  `examples/web-app/https.hpp`, moves into async-io's `legacy.hpp` as
                  `io::converted_t` (the inverse of `legacy_stream`; it goes when
                  `legacy.hpp` goes), at the start of E9's http item (the tls_stream
                  self-review, 2026-12-14).
            - [ ] HTTP/2's per-stream table (500 before HEADERS, `RST_STREAM` after):
                  `http2::server` calls the buffered handler with no catch (E9's http
                  sub-item, its first part): a throwing route escapes into a detached task
                  and the executor panics, so one bad request takes an HTTP/2 image down.
                  A catch around the call, 500 before HEADERS and `RST_STREAM` after,
                  `handler_failures` and `on_failure` shared with http. It blocks any
                  composition serving HTTP/2, not `web`. It also closes WEB-6 of
                  `plan/phase-12d-application-libraries.md` (web's review): `web`'s
                  plain table throwing under `http2`, and a coroutine table's
                  `awaited_response`, which `http2` must await or refuse at compile time.
      - [x] Whether `io::byte_stream` gains an abort operation (TCP RST) for item 19's
            aborted stream. Decided: a refinement, `io::abortable_stream` (`abort()
            noexcept`: queues the reset, never awaits; the peer reads `connection_reset`,
            never end of stream), not a requirement of `byte_stream`, so a stream with
            no reset (the PL011 serial stream, test doubles) still satisfies it and is
            closed instead (decision 0096 item 19's text). Implemented on native TCP
            (`tcp_stream`, `tcp6_stream`), io_uring's `tcp_stream` (`SO_LINGER` 0) and
            `sim::stream`; `scripted_stream` records it. Evidence: the stream contract's
            `abort_resets_peer` and `abort_before_read` in `simulation_contracts_test`,
            `netstack_test` and `uring_test`, and a simulator case for a read after the
            reset arrived; mutations killed in the three components' specs.
            - [x] `tls_stream` forwards `abort()` to its transport (no close_notify, no
                  alert), and `io::legacy_stream<tls::stream<...>>`, the form http's
                  server takes, is an `io::abortable_stream`, so an HTTPS response aborted
                  after its head resets the TCP stream. Evidence: `tls_stream_test`'s
                  contract cases `abort_resets_peer` and `abort_before_read`, "abort()
                  aborts the transport, with no close_notify before the reset" and its
                  static assertion; the mutation in
                  `libraries/security/tls-stream/tests/mutations.json`.
                - [ ] No HTTPS test drives http's handler boundary to the abort (a
                      streaming handler throwing after its head, over TLS): the web-app's
                      HTTPS twin or E9's http item.
      - [x] A new .claude/rules/errors.md, loaded with `.hpp` and `.cpp` files: the how of
            decision 0096 items 11 to 17, citing 0096 for the why. It replaces the
            error sentences spread over `code.md`, the `new-library` conventions and
            SKILL.md, and gives one example of an item-4 classification comment.
            Evidence: `.claude/rules/errors.md` (its example is the comment on
            `http/server.hpp`'s handler boundary); the interim E8 sentences rewritten in
            `CLAUDE.md`, `ARCHITECTURE.md`, `plan/rules.md`, `code.md` and the
            `new-library` skill; `.claude/README.md` lists the rule.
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
            - [x] The first step, `core` and `async-io`: the item-4 choices per concept,
                  the shapes, the suites against the simulated implementations. Evidence:
                  each concept's comment in `async-io`'s `concepts.hpp` (and `timer.hpp`)
                  names its values and kinds with the class behind each; async-io's
                  README `### Errors` is the table. `io::outcome<T>` is the value form
                  (`io::result<T>` the same type under its old name, for unconverted
                  code), `io::completion<T>` holds an `outcome` and its lease;
                  `raise_failure` gives each `errc` its kind, `raise_failures` is a
                  converted awaiter's last step, and a `slot_awaiter` policy that
                  declares `outcome(error)` throws (`raising_policy`). The stream,
                  datagram, packet and clock suites expect the kinds from a fixture with
                  `throws_failures` (`converted_fixture`, `VTR_CONTRACT_THROWS`) and gain
                  `closed_end_throws`, `bind_in_use`, `closed_socket_throws`,
                  `transmit_refuses`, `failed_device_throws`; `simulation`'s stream,
                  datagram socket and packet port are converted and pass them
                  (`simulation_contracts_test`); `async_io_test` covers the mapping, the
                  value predicates and the raising awaiter. Mutations killed:
                  `libraries/io/async-io/tests/mutations.json`,
                  `libraries/io/simulation/tests/mutations.json` (but the datagram
                  socket's own values, which no simulated case can produce: the
                  Datagrams item's ICMP case covers them). The adapters left
                  (each family item below removes its share): `simulation`'s
                  `legacy::stream`, `legacy::make_stream_pair` and
                  `legacy::datagram_socket`; `byte_stream` accepting
                  `shutdown_write()` returning `io::result<void>`; `converted_stream`;
                  the suites' unconverted branches and `converted_fixture`; the
                  `io::result` name. `grep -rn "sim::legacy::"` lists the callers.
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
                - [x] Decided: a generic adapter, not converted callers. `vtr/io/legacy.hpp`
                      (`io::legacy_stream<S>`, `legacy_listener<L>`,
                      `legacy_stream_source<Src>`, `make_legacy_op`, `legacy_connect`,
                      `legacy_open`) derives from the converted type, so endpoints,
                      `set_nodelay` and test-double controls stay reachable, and returns a
                      thrown failure as its code with an empty lease (the converted op
                      released it while throwing; `io::write_all` copes). Converting the
                      callers is E9's and larger (http alone has six test files and the
                      fuzz target on the old form). Per-library names:
                      `vtr/net/legacy.hpp` (`net::legacy::tcp_stream`, `tcp_listen`,
                      `tcp_connect`, the sources). Instantiation sites: http's tests and
                      `pipeline_fuzz`, http2's adapter test, tls-stream's tests, bench and
                      example, `tests/freestanding/http_exceptions.cpp`,
                      `tests/integration/http_failure_test.cpp`, dns's resolver and test,
                      `examples/web-app` (kernel, linux_tap, uefi, rpi_app, sim/host, env,
                      board_gem, board_nic, https, peers, long_runs),
                      `examples/https/sim.cpp`, `examples/hosted-http-client/sim.cpp`,
                      `examples/multicore-http/sim.cpp`, `examples/multiqueue-http`
                      (mq_http, sim, uefi), `examples/reverse-proxy/sim.cpp`.
                - [x] The doubles: `failing.hpp`'s stream and listener throw (a catching
                      retry loop suspends once per attempt: `async_io_test`),
                      `scripted_stream` throws; `sim::stream` is converted only, and
                      `sim::legacy::stream` is `io::legacy_stream<sim::stream>`; a simulated
                      read into a full lease throws `invalid_argument`.
                - [x] netstack: `tcp_stream`, `tcp6_stream`, listeners and connects throw
                      (README, Errors); `netstack_test` and `netstack_ipv6_test` fixtures
                      declare `throws_failures`; stream contract cases
                      `closed_end_throws` and the new `misuse_throws` (a read into a full
                      lease, a write after `shutdown_write()`); the stream source suite's
                      converted `refused` branch runs in `dns_test`.
                - [x] io_uring: `tcp_stream`, `tcp_listener::listen` and `connect` throw
                      (README, Errors); a read into a full lease throws
                      `invalid_argument`, a write after the shutdown and an operation on a
                      stream closed under it `state_conflict` (`closed`, not `canceled`);
                      `uring_test`'s fixtures declare `throws_failures`.
                      `vtr/uring/legacy.hpp` keeps the callers (http's and http2's
                      examples, the web-app, https, hosted-http-client, multicore-http and
                      reverse-proxy Linux builds, `http_failure_test`) on the old form.
                    - [ ] A send that a requested cancel cuts short is `canceled`
                          (`op_payload::cancel_asked`), but no test makes the kernel cut
                          it short every time: `uring_test`'s zero-copy cancel case hits
                          it only under load, and its mutation survives on a quiet
                          machine (`tests/mutations.json`). Needs a case that forces a
                          partial send before the cancel.
                - [x] The PL011 stream throws (`hal/arm` README, Errors); `arm_test`'s
                      fixture declares `throws_failures`; `pl011_fuzz` catches the kinds
                      its sequences cause; `uart_demo` counts a thrown failure as bad
                      (`kernel_uart_*_qemu` pass on raspi3b, raspi4b, virt and zcu102).
                - [x] `tls_stream` converted (decided by Claude, 2026-12-14, from the
                      Streams self-review: a worker of its own beside Datagrams). It takes
                      a converted transport (`io::converted_stream Inner`) and is one:
                      read, write, `shutdown_write()` and `update_key()` throw, the
                      transport's failures caught at one boundary (`detail::transport_op`,
                      the code kept and thrown again as `raise_failure`'s kind),
                      `abort()` forwarded; `handshake()` returns `bool` (false: canceled)
                      and `update_key()` `bool` (false: no room, exhaustion). Decided
                      here (README `### Errors`):
                      - Every TLS error alert, ours or the peer's, throws: it ends the
                        connection (RFC 8446 6.2), so a peer causes at most one per
                        connection, as a TCP reset (R3), never one per record; no TLS
                        record error stays a value, because none leaves the connection
                        usable. The values are close_notify (end of stream), the
                        warnings and records the core absorbs (user_canceled, a
                        compatibility change_cipher_spec, KeyUpdate), and cancellation.
                      - The kind is the alert's class, the same on both sides (`tls`'s new
                        `alert_domain`, `to_errc`, `raise_alert`; the alert is the
                        detail): `authentication_failure` for a refused certificate,
                        signature, MAC, PSK or access (bad_record_mac, bad_certificate,
                        unsupported_certificate, certificate_revoked, _expired, _unknown,
                        unknown_ca, access_denied, decrypt_error,
                        bad_certificate_status_response, unknown_psk_identity,
                        certificate_required); `connection_failure` for internal_error
                        (and the warnings, never raised); `protocol_failure` for the
                        rest. A truncation and close_notify during the handshake are
                        `connection_failure` (`connection_reset`).
                      - A fatal alert breaks the stream: every later read, write,
                        `shutdown_write()` and `update_key()` throws the same failure;
                        our alert still goes out, then nothing (6.2).
                      - `abort()` sends no close_notify and no alert: it drops what is
                        held and aborts the transport (a TCP reset).
                      - Misuse (R10): `state_conflict` (`closed`) after close and for a
                        write after the shutdown (was invalid_argument),
                        (`not_connected`) before the handshake; `invalid_argument` for a
                        read into a full lease and a second handshake. An operation that
                        did not ask for the cancellation that ended the output throws
                        `state_conflict` (`canceled`) (item 16).
                      Sites on the old form through `io::legacy_stream<tls::stream<...>>`
                      over the converted transport: `examples/https` (`https_app.hpp`,
                      `https_h2.hpp`, `https.cpp`, `sim.cpp`), the web-app's `https.hpp`,
                      `sim/https.cpp`, `sim/peers.cpp`; tls-stream's tests, bench and
                      example use the converted `sim::stream` directly. Evidence:
                      `tls_stream_test` (the fixture declares `throws_failures`; every
                      contract case, ideal and rough; the kinds of a failed handshake, a
                      later alert, a truncation, a transport's thrown failure, misuse,
                      the abort), `tls_record_test` (each alert's kind), `https_*` and
                      `m1_sim_https*`; mutations in
                      `libraries/security/tls-stream/tests/mutations.json` and three in
                      `libraries/security/tls/tests/mutations.json`, all killed. Found on
                      the way: "a read waiting for room in `out` observes its cancel
                      token" no longer reached that wait (tls answers a flood of
                      KeyUpdate requests once between two writes of data, so the flood
                      never filled `out`; the token mutation survived); it now fills
                      `out` with data first, and the mutation is killed.
                    - [ ] The transport's detail (its domain) is not kept across the
                          boundary: only the code is thrown again.
                - [ ] `sim::legacy::stream`, `legacy::make_stream_pair`, `byte_stream`'s
                      `io::result<void>` `shutdown_write()` and `converted_stream` stay:
                      http's and http2's tests still use the old form through the
                      adapter (E9); tls-stream's no longer do.
                - [x] `socket_source_contract.hpp`'s converted branch: done with
                      Datagrams (a converted fixture's `open()` returns the socket;
                      `dns_test`'s native fixture and `uring_test`'s declare
                      `throws_failures`).
            - [x] Datagrams: netstack's `udp_socket` and `udp6_socket`, io_uring's
                  `udp_socket` (bind throws; ICMP codes values per
                  `is_datagram_outcome`; `message_too_long` throws `invalid_argument`);
                  fixtures in `netstack_test`, `netstack_ipv6_test` and `uring_test`. A
                  datagram-suite case that an ICMP-derived error is a value on the next
                  receive or send, with a fixture that can make one (netstack's ICMP
                  port unreachable; the simulator has no model). `sim::legacy::datagram_socket`
                  goes once ntp's and quic's tests use the converted socket (E9's net
                  item, or here with an adapter). The Streams adapter is reused as is
                  (`make_legacy_op`, `legacy_open` for bind) plus a
                  `legacy_datagram_socket<S>` of about 30 lines and a per-library aliases
                  header; `detail::legacy_result` covers the receive's type if it is not a
                  `completion<size_t>`. `socket_source_contract.hpp`'s converted branch
                  (above, under Streams) is done here. Landed: the three sockets throw
                  (netstack, uring and simulation READMEs, Errors); `io::legacy_datagram_socket`,
                  `io::legacy_socket_source` and `legacy_open` of a socket, with
                  `net::legacy` and `uring::legacy` aliases, used by dhcp's, dhcp6's,
                  dns's and mdns's tests, `sntp-tool`, `quic`'s `hq`, the web-app
                  compositions and twin, and `multiqueue-http`; the datagram suite's
                  `icmp_error_is_value` (fixtures with `refused_pair()`: netstack's
                  connected socket and a port unreachable, which now reports
                  `connection_refused` once on its next receive or send; uring with
                  `IP_RECVERR`; the simulator's new `refuse_unbound` model, which kills
                  the `datagram_values` mutation); mutations in the four components'
                  `tests/mutations.json`.
                - [ ] `sim::legacy::datagram_socket` stays (now over the adapter): ntp's
                      and quic's tests still use it (E9's net item).
                - [ ] `udp6_socket` has no connect, so it never reports a refusal on a
                      receive or send (only `take_error()`); a `udp6_connect` would
                      bring it level with IPv4.
                - [ ] io_uring's unconnected socket hears of ICMP errors only with
                      `IP_RECVERR`, which `udp_options` does not offer; a caller sets it
                      through `fd()` (as the test does).
                - [x] mdns's responder calls `set_ttl` on its socket from a `noexcept`
                      constructor: on io_uring a refusal now throws, which there
                      terminates. Done: `legacy_datagram_socket::set_ttl` returns the
                      code, as the old member did.
            - [x] Packet devices: virtio-net (`hal/virtio`), e1000e and igb
                  (`hal/e1000`), Cadence GEM (`hal/cadence`, `gem_demo`), LAN95xx and the
                  USB ECM device (`hal/lan95xx`, `libraries/platform/usb`, `hal/dwc2`,
                  `hal/xhci`), the TAP devices (`hal/linux/uring/include/vtr/uring/tap.hpp`)
                  and netstack's test `offload_port`: a `fail_device()` fault switch per
                  model, the slot_awaiter `outcome` or `raise_failures` in each receive,
                  `try_transmit` throwing `invalid_argument` and `io_failure`, and
                  `segmentation_contract.hpp`'s refusal throwing `invalid_argument`.
                  `try_transmit`'s type is already `io::outcome<void>`: no adapter.
                  `try_transmit`'s refusal of a frame over MTU+14 refuses an 802.1Q-tagged
                  frame (MTU+18): allow the tag, with a test. From the Block devices
                  self-review (2026-12-14): a per-family `raise_packet_failure` as the
                  slot_awaiter policy's `raise` (link down and a removed USB function
                  `io_failure` with the code kept, a refused frame `invalid_argument`, a
                  full transmit ring a `no_buffer_space` value); the contract's `guarded`
                  wrapper; a failing packet device and fixture in async-io's own tests
                  (`segmentation_contract`'s refusal check too); error detail in the
                  READMEs from the start (the driver headers are near their
                  `header-bodies` limits); don't trust a simulated model's partial-data or
                  cancel timing without a case that waits for it. Done: `vtr/io/packet.hpp`
                  (`frame_fits`, `is_packet_outcome`, `raise_packet_failure`,
                  `packet_failures`, `packet_received`); every listed device's receive and
                  `try_transmit` throw (no adapter: netstack's `attach_device` and receive
                  loops are the boundary); the contract's `transmit_refuses`,
                  `tagged_frame` and `failed_device_throws` run on each (a fault switch per
                  model: virtio's DEVICE_NEEDS_RESET, e1000's removal, GEM's stuck
                  transmitter, an unplugged USB function, a deleted TAP interface);
                  `failing_packet_device` in async-io's own tests.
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
                - [x] Callers that call a converted packet device's `receive` or
                      `try_transmit` directly, without a catch: a device failure now
                      escapes their detached task and panics. Each needs a catch as
                      `.claude/rules/errors.md` ("Coroutines") says: record the failure,
                      leave the handler, then act. Done, as listed below: the demos
                      through `demo/catching.hpp` (QEMU: a refused frame and a refused
                      receive on USB and xHCI ECM, a refused frame and a receive after
                      `shutdown()` on the GEM); the web-app twin through `sim/host.hpp`'s
                      `send_frame`, `receive_frame` and `port_failures` (the boards'
                      bridges too, which the list missed: `m1_sim_port` and each board's
                      `_port`); `mq_http_sim`'s "a failed feed drops the frame";
                      `tcp_differential`'s "a failed native port ends the capture".
                      Mutations in `examples/web-app/tests/mutations.json`,
                      `examples/multiqueue-http/mutations.json`,
                      `tests/interoperability/mutations.json` and
                      `platforms/aarch64-kernel/tests/mutations.json`.
                - [ ] The demos' device failures (a failed GEM, a detached USB
                      function) cannot be caused on QEMU: the catches' failure paths
                      run there only for refusals and `closed`. The hal tests'
                      `fail_device()` cases cover the devices' throws.
                - [ ] The simulated `packet_port` has no `closed` state, so the twin's
                      receive loops end on `closed` (`ends_receive_loop`) by code only;
                      no test reaches it.
                - [ ] The drivers' own examples and benchmarks call `receive` and
                      `try_transmit` without a catch (a model's failure would panic
                      them; none injects one): `hal/cadence` (`gem_example`,
                      `gem_bench`), `hal/dwc2` (`dwc2_example`), `hal/e1000`
                      (`e1000_example`, `e1000_bench`), `hal/lan95xx`
                      (`lan95xx_example`, `lan95xx_bench`), `hal/virtio`
                      (`virtio_example`, `virtio_bench`), `hal/xhci` (`xhci_example`).
                      An example shows the catch the README's Errors asks for.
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
            - [x] The bodies of `hal/nvme`'s `nvme.hpp`, `hal/virtio`'s `blk.hpp` and
                  `libraries/storage/sd`'s `card.hpp` move into `detail/` as a pure move
                  (upkeep), so each header gets back a short summary of its errors (the
                  Block devices self-review: three headers at their `header-bodies`
                  limits pushed it into the READMEs).
                  - [x] `nvme.hpp` (to `detail/nvme_impl.hpp`) and `card.hpp` (to
                        `detail/card_impl.hpp`): each header's comment has its Errors
                        paragraph again (kinds, codes, values), the README every case.
                  - [x] `blk.hpp` (to `detail/blk_impl.hpp`): its header comment has the
                        errors summary (`Throws`).
            - [x] Block devices: NVMe (`hal/nvme`), virtio-blk (`hal/virtio`), SD
                  (`hal/sdhci`, `libraries/storage/sd`), io_uring's `block_file`,
                  `block`'s `memory_device`, and `block.hpp`'s `check_block_*` helpers
                  (throwing forms; a write to a read-only device `state_conflict`
                  (`read_only`) in place of `unsupported`). `block_contract.hpp` gets the
                  converted branch: a refused request throws `invalid_argument` with the
                  lease back in the pool and the device serving the next request; an
                  injected fault throws `io_failure`. Its callers (`fat`, `exfat`,
                  partitions, `examples/storage-demo`) are E9's storage item: an adapter
                  or the callers converted with it, decided first. Done: decided, the
                  adapter (`io::legacy_block_device<D>`, deriving from `D` so a driver is
                  built in place; aliases `block::legacy::memory_device`,
                  `virtio::legacy::blk_device`, `nvme::legacy::device`,
                  `sd::legacy::card`): FAT's calls are few, but converting them means
                  FAT's whole error model and its exception safety (cache, `need_flush_`),
                  which is E9's; partition rereads its borrowed scratch lease after a
                  failed primary, so the adapter gives a borrowed lease back as it went
                  in. Each device's policy derives from `io::block_failures`
                  (`raise_block_failure`: a device's own `timed_out`, `not_connected` are
                  `io_failure`, not the network kinds); the SD card, a task, throws
                  through `io::block_failed`. Values everywhere: the bytes, `canceled`,
                  `no_buffer_space` (a full queue, a DMA mapping refused, the SD card
                  busy, `ENOMEM`/`EAGAIN`). Throws: `io_failure` (device faults, short
                  transfers, timeouts, a removed card, power cut, NEEDS_RESET),
                  `invalid_argument` (refusals; UNSUPP and Invalid Opcode as
                  `unsupported`), `state_conflict` (`read_only`; `closed` after shutdown
                  or before the SD card's init). `uring::block_file::open` throws.
                  Deviation: `check_block_*` keep returning the code, not throwing, since
                  every caller runs in a `noexcept` `await_suspend` and the awaiter raises
                  it (async-io README, Errors). The suite gains `failed_device_throws`
                  (a fixture's `fail_device()`), `buffers_free()` checks, and fails a case
                  on a stray throw instead of panicking. Tests: each device's tests and
                  `async_io_test`; mutations in async-io's, block's, virtio's, nvme's,
                  uring's, sd's and sdhci's `tests/mutations.json`, each killed.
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
            - [x] Clock and memory provider: the item-4 sentences of `timer.hpp` moved
                  into `vtr::time::clock`'s comment (`libraries/core/time`) and the
                  memory provider concept's (`allocators`); `provider_contract` checks
                  `deallocate` is `noexcept`; every clock's `now()` `noexcept` (two run
                  `clock_contract`, which now checks it; the TSC and the board clocks
                  do not). Done: the `clock` concept requires a `noexcept` `now()` and
                  `memory_provider` a `noexcept` `deallocate`, so every clock and
                  provider is checked where it is used (each already was; `time_test`
                  and `allocators_test` show a throwing one is refused); the board
                  clocks (TSC, Arm generic timer, RV32 machine timer, Cortex-M timer) run
                  `clock_contract` on QEMU (`clock_contract_qemu`, `tests/freestanding/`).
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
                - [x] The sweep, where no caller needs the old form: every contract
                      fixture was converted (a census build with `converted_fixture`
                      required failed only in `dwc2_test`'s and `xhci_test`'s ECM
                      fixtures, which gained `fail_device()` (the function detached),
                      `buffers_free()` and `refuses_vlan_tag`), so the stream, datagram,
                      packet, segmentation, block, socket source and stream source
                      suites lost their unconverted branches, `report.hpp` lost
                      `converted_fixture`, and the fixtures their `throws_failures`.
                      The packet suite needs `fail_device()` unless a fixture declares
                      `no_fault_switch` (`gem_demo.cpp`: QEMU's GEM cannot fail; the
                      register model's `gem_test` runs the case).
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
- [x] Before E6: the interim "until E6" sentences carry one fixed marker phrase, and a
      script lists every sentence that has it, so E6 removes them all (seven files and
      three spellings today). Evidence: the marker `until 13j's E<n>`;
      `tools/interim.py E6` lists the sentences (21 in 15 files when it landed) and
      `tools/interim.py variants` the wording that misses the marker;
      `tools/tests/test_interim.py`, 9 of 9 mutations killed
      (`tools/tests/interim_mutations.json`).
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

13h's D23 (`noexcept` checks) lands before M5 and is this phase's first boundary.
