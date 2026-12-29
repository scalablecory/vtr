# Phase 13j: designing vtr around C++ exceptions, with RTTI: ticked items

The ticked items of [phase 13j](../phase-13j-exceptions.md), an open phase,
moved here on 2026-12-14 (plan/rules.md, "What a tick claims"), each with its
original text, in its original order, under the phase file's headings. The
phase file keeps a one-line stub for each. An "Under:" line names an open
parent that stayed in the phase file; an unticked sub-item of a ticked item
stayed there too, under its stub.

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
- Under: E4b. RTTI in the no-OS runtime (`libraries/core/cxxabi`): (open)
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
      - [x] GCC's Arm backend drops the callee-saved saves of a `noreturn` `nothrow`
            function (its "volatile" functions): the propagating entry points are no
            longer `noexcept`, and since E6 every file builds with exceptions. The check
            that a new such function on a throw path keeps its saves is E6's guard.
- Under: E6. Runtime tests on all five no-OS presets: (open)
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
      - [x] nested throws, pool exhaustion and a frame with no table, on all five
            presets. Evidence in `tests/freestanding/unwind_frames.cpp`: nested try
            blocks, a throw inside a handler (two exceptions held at once) and inside a
            destructor that a cleanup runs, caught there (`unwind_frames_qemu`);
            `unwind_frames_exhaust_qemu` (a fifth exception while four are held panics);
            a backtrace from below a frame built with no unwind table
            (`tests/freestanding/no_table.cpp`) ends at it, "unwind no table ok", and
            `unwind_frames_no_table_qemu` throws through it into `std::terminate`.
            - [x] (Needs 13h's image-handler hook first.) An ISR frame on every
                  preset (a throw inside an interrupt handler
                  panics; a backtrace from one stops cleanly). Evidence:
                  `interrupt_hook_throw_qemu` on the five no-OS presets (the hook throws
                  through a `volatile` pointer; the `noexcept` hook's LSDA ends it in
                  `std::terminate`, status 35); `interrupt_hook_qemu` backtraces from the
                  hook: on x86-64 and AArch64 it ends cleanly at the entry stub (four
                  frames), on RV32 at the stack switch (three), on Cortex-M it crosses
                  the EXC_RETURN (the item above).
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
      - [x] `when_all(io::cancel_source&, tasks...)` in the executor (beside `when_any`),
            canceling the other children on the first throw; `coro`'s `when_all` keeps
            them running because it can't see a cancel source. Before 12d's handlers fan
            out. Landed: `vtr/exec/when_all.hpp`; `executor_exception_test` (a throw
            cancels the sibling on the token, the one without it runs on, the join
            rethrows after the last; all returning requests nothing) on linux-gcc and
            linux-clang; `coro_exceptions_qemu`'s "coro join" case on the no-OS presets;
            mutations in the executor's `tests/mutations.json`.
- [x] Before E6: the interim "until E6" sentences carry one fixed marker phrase, and a
      script lists every sentence that has it, so E6 removes them all (seven files and
      three spellings today). Evidence: the marker `until 13j's E<n>`;
      `tools/interim.py E6` lists the sentences (21 in 15 files when it landed) and
      `tools/interim.py variants` the wording that misses the marker;
      `tools/tests/test_interim.py`, 9 of 9 mutations killed
      (`tools/tests/interim_mutations.json`).
- [x] E1. Decision record: decisions 1 to 8... (done: plan/done/phase-13j-exceptions.md)
- [x] E2. Build: presets and linker scripts... (done: plan/done/phase-13j-exceptions.md)
- [x] E4b. RTTI in the no-OS runtime (`libraries/core/cxxabi`):
      - [x] the `__cxxabiv1` type-info... (done: plan/done/phase-13j-exceptions.md)
      - [x] handler matching through them... (done: plan/done/phase-13j-exceptions.md)
      - [x] the size of type-info data in the... (done: plan/done/phase-13j-exceptions.md)
- Under "Coroutine frames, two defects found with coro's usage guide (12l)":
  - [x] `when_all` frees the wrappers already made, and their tasks, when the frame of a
        later one is refused: a `detail::when_all_child` owns its frame until it is started
        (`coro_refused_test`). hello_web grows by 80 bytes of code (the unwinding, and the
        handles set to null), hello_minimal by none.
  - [x] `dns::connector`'s racing connect ends the race and throws `out_of_space` when a
        lookup's or an attempt's frame is refused. It panicked, as it left while its other
        children ran: found by looking for other places that make several frames before one
        owner has them all. `exec::when_all` and `when_any` pass tasks, which own their
        frames, on to `when_all`; `http2` and `http3` make one frame a stream and check it.
  - [x] A scope that a throw can leave: `exec::with_scope` gives the scope to a function,
        and joins it whatever happens. `with_scope`'s test refuses each of its nine frames
        in turn, and every time the tasks already started end and the refusal is thrown.
        `exec::task_scope` stays for a scope that is a member; left between two spawns by
        a throw it panics, a hazard in the executor's README.
    - [x] The aarch64 kernel's `uart_demo` starts its tasks in an `exec::with_scope`: a
          refused frame stops those that run and ends the demo as failed.
  - [x] An object passed after `std::allocator_arg`, or returned by
        `coroutine_frame_allocator()`, that is no `alloc::allocator` is a compile error
        that names what it lacks (`coro_frames_refused_1` to `_11`), at no cost in an
        image; a private `coroutine_frame_allocator()` too, but in a final class (README),
        and one whose constraints are not met, which nothing tells from a private one:
        `dns`'s IPv4 `connector` had such a one, and now returns the default pool. All
        were ignored, and the frame came from the default pool. `alloc::arena` stays such an
        object, and `frame.hpp`'s comment no longer names it: decision 0040's amendment
        has the reasons and the alternative. Nothing in the tree passed one.
- Under "Logical stack traces, T1 to T10 (the owner, 2026-12-14: a trace for every throw that shows the co_await chain, through coroutines, with nothing at throw or call sites, and an exception model that is the best available)":
  - [x] T4. Linux capture by interposition (0107 item 7): the capture target links
        an object defining `__cxa_throw` and `__cxa_allocate_exception` that call
        the library's through `dlsym(RTLD_NEXT)`, and drops `--wrap` and
        `-static-libstdc++` on Linux (images keep `--wrap`). Done when a test
        throws from inside libstdc++.so (`vector::at`) and finds its trace,
        hello_web's text loses the +225 KB `-static-libstdc++` brought (its
        footprint gate re-baselined), and decision 0105's item 5 text is superseded
        in 0107's acceptance. Landed as `hal/linux/throw-trace-linux` (linux-gcc
        hello_web text 747,061 to 522,588 bytes; linux-clang 276,787).
    - [x] On linux-clang `hello_web_linux` and `hello_web_twin` failed: the page's
          frames stay mangled (`__cxa_demangle` refuses Clang 20's `Tk`
          constrained-parameter mangling in `vtr::raise<state_conflict>`) and
          `fail()` was inlined into the route's matcher. `fail()` and `fail_plain()`
          are noinline; the tests accept the raise demangled (GCC) or mangled
          (Clang), and `hosted_symbols` documents the mangled fallback.
- Under "T4. Linux capture by interposition (0107 item 7)":
  - [x] The new component's adversarial review (the `adversarial-review` skill):
        `plan/reviews/2026-12-15-throw-trace-linux.md`.
    - [x] TTL-2: the abort when no C++ runtime defines `__cxa_throw` had no test:
          a death test in a child process. Landed: `definition_or_abort`, the
          lookup and its abort, tested in a forked child.
- Under "The new component's adversarial review (the adversarial-review skill)":
  - [x] TTL-1: every thread's throw goes through the capture's one four-slot
        ring, written without a lock (TSan: 21 races at 4 threads; 56.8% of
        catches find no record at 8 threads): a ring per thread when hosted (per
        core through T5), or a documented single-thread limit with a test.
        Landed: `constinit thread_local` ring and counters when hosted (images
        unchanged); hello_web's capture +93 bytes on linux-clang, +143 on
        linux-gcc (`footprint.py diff --symbols`, both with TTL-2's function).
- Under "E8. The I/O concepts and contract suites (stream, datagram, packet, block, clock, memory provider) redesigned around decision 4":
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
        - [x] HTTP/2's per-stream table (500 before HEADERS, `RST_STREAM` after):
              `http2::server` calls the buffered handler with no catch (E9's http
              sub-item, its first part): a throwing route escapes into a detached task
              and the executor panics, so one bad request takes an HTTP/2 image down.
              A catch around the call, 500 before HEADERS and `RST_STREAM` after,
              `handler_failures` and `on_failure` shared with http. It blocks any
              composition serving HTTP/2, not `web`. It also closes WEB-6 of
              `plan/phase-12d-application-libraries.md` (web's review): `web`'s
              plain table throwing under `http2`, and a coroutine table's
              `awaited_response`, which `http2` must await or refuse at compile time.
              Landed with 12g (c)'s awaited kind: the catch at both kinds' call,
              `on_failure` and `failure_response` as http's (`http2_awaited_test`,
              `web_h2_test`). Both kinds buffer the response, so a throw always comes
              before HEADERS: the `RST_STREAM` row has no case until a streaming kind.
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
- Under "Whether io::byte_stream gains an abort operation (TCP RST) for item 19's aborted stream":
  - [x] `tls_stream` forwards `abort()` to its transport (no close_notify, no
        alert), and `io::legacy_stream<tls::stream<...>>`, the form http's
        server takes, is an `io::abortable_stream`, so an HTTPS response aborted
        after its head resets the TCP stream. Evidence: `tls_stream_test`'s
        contract cases `abort_resets_peer` and `abort_before_read`, "abort()
        aborts the transport, with no close_notify before the reset" and its
        static assertion; the mutation in
        `libraries/security/tls-stream/tests/mutations.json`.
- Under "E8. The I/O concepts and contract suites (stream, datagram, packet, block, clock, memory provider) redesigned around decision 4":
  - [x] A new .claude/rules/errors.md, loaded with `.hpp` and `.cpp` files: the how of
        decision 0096 items 11 to 17, citing 0096 for the why. It replaces the
        error sentences spread over `code.md`, the `new-library` conventions and
        SKILL.md, and gives one example of an item-4 classification comment.
        Evidence: `.claude/rules/errors.md` (its example is the comment on
        `http/server.hpp`'s handler boundary); the interim E8 sentences rewritten in
        `CLAUDE.md`, `ARCHITECTURE.md`, `plan/rules.md`, `code.md` and the
        `new-library` skill; `.claude/README.md` lists the rule.
- Under "The redesign itself (this item's first line)":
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
- Under "Streams (one worker; before datagrams, both touch netstack and uring)":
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
  - [x] `socket_source_contract.hpp`'s converted branch: done with
        Datagrams (a converted fixture's `open()` returns the socket;
        `dns_test`'s native fixture and `uring_test`'s declare
        `throws_failures`).
- Under "The redesign itself (this item's first line)":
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
- Under "Order (the core step's self-review, 2026-12-14)":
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
- [x] Before E6: the interim "until E6"... (done: plan/done/phase-13j-exceptions.md)
