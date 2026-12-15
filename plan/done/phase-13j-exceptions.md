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
