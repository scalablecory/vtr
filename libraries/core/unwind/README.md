# unwind

Status: experimental (0.1.0). Decision 0096.

Names: target `vtr::unwind`, include `<vtr/unwind/...>`, namespace `vtr::unwind`.

The unwinder the no-OS images throw through (decision 0096 item 2). On x86-64, AArch64
and RV32 it reads an image's `.eh_frame` and `.eh_frame_hdr`, finds a frame's caller by
its call frame information, and runs the Itanium C++ ABI's two-phase raise; on 32-bit
Arm (Cortex-M) it reads `.ARM.exidx` and `.ARM.extab` and runs the Arm EHABI's raise,
whose personality routines unwind their own frames. Portable: the parsing, the
interpreters and both engines are templates over an architecture descriptor and a
memory policy, so every architecture is tested on any host; the register save and
restore, which are assembly, live in the architecture's `hal/` component. It is not the
C++ runtime: the C++ personality routine, the LSDA and `__cxa_*` are `cxxabi`'s.
[USAGE.md](USAGE.md) shows it in use.

- `.eh_frame` CIEs and FDEs: versions 1, 3 and 4, augmentations z, L, P, R, S, B and G,
  every DW_EH_PE pointer form but text- and function-relative.
- Every DWARF 5 call frame instruction, DW_CFA_GNU_args_size,
  DW_CFA_GNU_negative_offset_extended and AArch64's negate_ra_state.
- DWARF expressions for CFA and register rules, bounded in stack and steps.
- The `.eh_frame_hdr` binary search, and a scan of `.eh_frame` without it.
- A frame cursor for x86-64, AArch64 and RV32: trap frames, args_size, a frame bound.
- Two-phase raise, resume, resume-or-rethrow, forced unwind and backtrace.
- The level I `_Unwind_*` ABI over the running image's tables (no-OS builds).
- The EHABI index search, every compact and generic entry form, every unwinding
  instruction, and `__aeabi_unwind_cpp_pr0`, `pr1` and `pr2` with the `_Unwind_VRS_*`
  calls.
- An EHABI backtrace from an interrupt or fault handler crosses the M-profile exception
  frame into the interrupted code.

API: `vtr/unwind/table.hpp` (`tables`, `find_fde`), `vtr/unwind/frame.hpp` (`cursor`,
`basic_context`), `vtr/unwind/raise.hpp` (`engine`, `exception_header`, `reason`,
`action`), `vtr/unwind/ehabi.hpp` (`ehabi::find_entry`),
`vtr/unwind/ehabi_instructions.hpp` (`ehabi::execute`), `vtr/unwind/ehabi_raise.hpp`
(`ehabi::engine`, `ehabi::control_block`), `vtr/unwind/ehabi_exception.hpp`
(`ehabi::interrupted_frame`, `ehabi::exception_frames`), `vtr/unwind/abi.hpp`
(`_Unwind_RaiseException` and the rest), `vtr/unwind/image.hpp` (`image_tables`),
`vtr/unwind/arch.hpp` (`x86_64`, `aarch64`, `riscv32`, `arm`, `registers`).

### Where the EHABI lives
In this component, selected by architecture (`VTR_UNWIND_DWARF` or `VTR_UNWIND_EHABI`
in `arch.hpp`): both unwinders share the failure codes, the memory policies, the
register record and the ABI's reason codes, and an image builds exactly one of them
(`src/abi.cpp` or `src/ehabi_abi.cpp`). The register save and restore are
`hal/cortex_m`'s, as the other architectures' are their `hal/` component's. `cxxabi`'s
personality routine serves both ABIs from one decision (its README).

```cpp
const vtr::unwind::tables<std::uint64_t> t{{hdr_bytes, hdr_address}, {frame_bytes, frame_address}};
const vtr::unwind::bounded_memory<std::uint64_t> stack{{stack_bytes, stack_address}};
vtr::unwind::cursor<vtr::unwind::x86_64, decltype(stack)> c(t, stack, registers);
while (c.locate().value_or(false) && c.step()) {
  use(c.context().regs.pc);  // each caller's return address
}
```

Example: `examples/unwind_example.cpp` (the rows of a prologue, and one step up a stack).
A running image prints the way to where it is with `vtr::platform::print_trace()`
(`platforms/uefi-common/src/trace.cpp`).

Standards: DWARF 5 (section 6.4, call frame information; 2.5, expressions); Linux
Standard Base Core 5.0 (10.5 and 10.6, `.eh_frame` and `.eh_frame_hdr`); Itanium C++
ABI exception handling (level I, 1.1 to 1.6); the x86-64 System V, AArch64 (AAPCS64)
and RISC-V (ilp32) psABIs' DWARF register numbers; Exception Handling ABI for the Arm
Architecture (IHI 0038: sections 6, 7, 9.2 and 10.3).

Untrusted input: the unwind tables an image carries and the stack it walks, which a
corrupted image or stack makes arbitrary; fuzzed by `unwind_cfi_fuzz` and
`unwind_ehabi_fuzz`.
Footprint gate: `unwind_footprint`.

## Files
- `include/vtr/unwind/arch.hpp`: the architecture descriptors, `registers<Arch>`, and the
  save and restore the `hal/` components define.
- `include/vtr/unwind/encoding.hpp`: the failure codes, `section`, the memory policies,
  the bounded reader of LEB128 and DW_EH_PE pointers.
- `include/vtr/unwind/cfi.hpp`: `.eh_frame` records, CIE and FDE parsing.
- `include/vtr/unwind/expression.hpp`: DWARF expression evaluation.
- `include/vtr/unwind/rows.hpp`: the row interpreter.
- `include/vtr/unwind/table.hpp`: the `.eh_frame_hdr` search and the scan.
- `include/vtr/unwind/frame.hpp`: the frame cursor and the context a personality sees.
- `include/vtr/unwind/raise.hpp`: the two-phase engine.
- `include/vtr/unwind/ehabi.hpp`: the EHABI index search and entry decoding.
- `include/vtr/unwind/ehabi_instructions.hpp`: the unwinding instruction stream and its
  interpreter.
- `include/vtr/unwind/ehabi_raise.hpp`: the EHABI control block, context, compact
  routines' work and engine.
- `include/vtr/unwind/ehabi_exception.hpp`: crossing an M-profile exception frame in a
  backtrace (`interrupted_frame`, the `exception_frames` policy).
- `include/vtr/unwind/abi.hpp`: the level I `_Unwind_*` declarations, and the EHABI's
  `_Unwind_VRS_*`, `_Unwind_Complete` and `__aeabi_unwind_cpp_pr*`.
- `include/vtr/unwind/image.hpp`: the running image's tables.
- `include/vtr/unwind/testing/builder.hpp`: hand-written tables and stacks for tests,
  the fuzz seeds and the benchmark (hosted).
- `include/vtr/unwind/testing/ehabi_builder.hpp`: hand-written `.ARM.exidx` and
  `.ARM.extab` for tests (hosted).
- `src/abi.cpp`: the level I entry points (no-OS x86-64, AArch64, RV32).
- `src/ehabi_abi.cpp`: the EHABI entry points and the compact routines (no-OS Arm).
- `src/image_tables.cpp`: the tables through the linker script's symbols.

## Ownership, cancellation, allocation
Nothing allocates, throws or holds state between calls. A `cursor` or `engine` borrows
its `tables` and memory policy, which must outlive it; the table bytes are read in
place. The ABI entry points keep their working state on the raising thread's stack and
abandon it when they install a landing pad. The `exception_header` is the language
runtime's; the unwinder writes only `private_1` and `private_2` (on Arm, the control
block's `unwinder_cache` and `pr_cache`: `ehabi_raise.hpp` says which words). Single
core: one raise at a time per stack, no shared state.

### Errors
Every parse and walk returns `std::expected<..., error>` (`truncated`, `malformed`,
`unsupported`, `limit`, `no_entry`, `memory`, `bad_register`): the tables are input, and
a corrupt one is an outcome, not a panic (decision 0096 item 4). The engine maps them to
the ABI's reason codes: a failure in the search phase is `fatal_phase1_error`, in the
cleanup phase `fatal_phase2_error`; a pc no FDE covers is the end of the stack.
The EHABI has one code for all of them, `_URC_FAILURE` (`reason::failure`).
`_Unwind_Resume` cannot return: when the cleanup phase fails it calls `std::terminate`,
the platform's panic.

## Limits and frames
`expression_stack` values and `expression_steps` operations per expression;
`remember_depth` nested remembered states; `max_frames` steps per walk; a register
rule's offset fits 32 bits. Past any of them: `limit`. No coroutine frames. Each ABI
entry keeps a `registers` record and a cursor (about a row of rules) on its stack: under
1 KiB on the 64-bit targets.

## Known hazards
- An image linked with another linker script must define the four table symbols
  `image.hpp` names, or the ABI layer does not link.
- A rule for a register the descriptor does not track is passed over by the search phase
  and the backtrace (on x86-64 an `ms_abi` function's saves of xmm6 to xmm15; on RV32
  fs0 to fs11 if a build enables F or D). The cleanup phase and the forced walk refuse to
  install a landing pad above such a frame (`fatal_phase2_error`, so `std::terminate`),
  since the pad would resume without those registers; a pad in the saving frame itself
  is installed. No image has one today: the UEFI entry is the outermost frame.
- `vtr_unwind_restore` leaves out the scratch registers it jumps through (x86-64 rdi and
  r11, AArch64 x16 and x17, RV32 t5 and t6, Arm r12 and lr), none of them an
  exception-data register.
- GCC's Arm backend drops the callee-saved register saves of a function that is both
  `noreturn` and `nothrow` (it calls them "volatile"), and under `-fno-exceptions` every
  function is `nothrow`. An exception leaves through `_Unwind_Resume` and
  `__cxa_end_cleanup`, whose callers' registers the unwind restores from their saves:
  so the entry points that propagate are not `noexcept` (every file builds with
  exceptions). `check.py lint`'s `noreturn-nothrow` refuses a `noreturn` `noexcept`
  function here and in `cxxabi`, and `cortex_m_propagating_saves` checks the image's
  entry points save every callee-saved register they write
  (`tools/footprint/propagating_saves.py`).
- A raise, a cleanup, a resume and a forced unwind never cross a Cortex-M exception
  frame: an EXC_RETURN or FNC_RETURN value in lr (0xfe000000 and up) is the end of the
  stack, so an exception thrown in a handler that no frame of the handler catches is
  unhandled (`std::terminate`), as a handler is `noexcept` anyway. A backtrace crosses
  an EXC_RETURN into the interrupted code (`ehabi_exception.hpp`: the stacked frame on
  MSP or PSP, basic or extended, the xPSR alignment word) and stops at a FNC_RETURN and
  at an EXC_RETURN it does not cross (DCRS or S clear, the reserved bit set: a reset's
  lr). The interrupted frame is looked up at its pc and unwound by its function's
  instructions, which are exact only past the prologue and before the epilogue: a
  backtrace from an interrupt that landed in either may report wrong callers.
- On DWARF targets a backtrace from an interrupt handler goes on into the interrupted code
  only in an image that links `vtr_interrupted_frames` (each HAL's
  `interrupted_frames.cpp`), as `vtr::platform::print_trace` does; in any other it ends at
  the HAL's entry stub, or RV32's switch to the interrupted stack.
- The callers of interrupted code are exact on x86-64 and RV32, whose tables are true at
  every instruction. On AArch64 Clang describes the stack only after the prologue, so an
  interrupt in a function's first or last instructions can give a missing or wrong caller
  (37 of 6,219 instructions in a probe of real functions). `print_trace` marks such
  callers. `-fasynchronous-unwind-tables` makes them exact, for 48,372 bytes in hello_web.
- A floating-point pop (VFP, or a WMMX control pop) is skipped, not restored: as on the
  DWARF side, the cleanup phase and the forced walk refuse to install a landing pad
  above such a frame. The Cortex-M images are soft-float, so none has one.

## Not supported
- The EHABI: pr1 and pr2 entries with descriptors (cleanups, catch clauses and
  exception specifications in the table, which only Arm's own compilers emit) fail
  every request but a backtrace's; Intel WMMX data pops are `unsupported`; personality
  routines other than the compact ones and the C++ one (`__gxx_personality_v0`) are
  called but never seen.
- AArch64 pointer authentication: a frame whose return address is signed
  (negate_ra_state) fails its step with `unsupported`; no image here signs.
- Text- and function-relative and aligned pointer encodings, DW_OP_regN,
  DW_OP_call_frame_cfa and typed or TLS expression operations: `unsupported`.
- Floating-point and vector registers beyond AArch64's d8 to d15: not tracked.

## Verification
Host tests for every architecture over hand-written tables and stacks: the parsers, the
row interpreter, the walks and both engines, with every malformed and unsupported form.
`x86_64_unwind_frames_test` (`hal/x86_64`) walks a compiler's own tables.
`unwind_frames_qemu` raises, unwinds and backtraces on real frames on kvm-x86_64,
qemu-aarch64, qemu-aarch64-kernel, qemu-riscv32 and qemu-cortex-m, `interrupt_hook_qemu`
backtraces from an interrupt handler into the code that it interrupted, and
`guides_panic_qemu` boots the usage guide's program, which crashes. `unwind_cfi_fuzz` and
`unwind_ehabi_fuzz` replay their seeds in ctest. What each test covers is in
`tests/README.md`, the mutations in `tests/mutations.json`.

## Benchmarks
Not measured: `unwind_bench` (FDE search through `.eh_frame_hdr` and by scan, row
computation, and one step to a caller) runs as `unwind_bench_smoke`, but the measurement
lock has not yet granted it a quiet machine; the open sub-item under phase 13j's E3 tracks
the numbers.
