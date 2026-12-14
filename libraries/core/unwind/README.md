# unwind

Status: experimental (0.1.0). Decision 0096.

Names: target `vtr::unwind`, include `<vtr/unwind/...>`, namespace `vtr::unwind`.

The DWARF unwinder the no-OS images throw through (decision 0096 item 2): it reads an
image's `.eh_frame` and `.eh_frame_hdr`, finds a frame's caller by its call frame
information, and runs the Itanium C++ ABI's two-phase raise over the frames. Portable:
the parsing, the rows and the engine are templates over an architecture descriptor and a
memory policy, so every architecture is tested on any host; the register save and
restore, which are assembly, live in the architecture's `hal/` component. It is not the
C++ runtime: the personality routine, the LSDA and `__cxa_*` are `cxxabi`'s, and ARM's
EHABI (Cortex-M) is 13j's E5.

- `.eh_frame` CIEs and FDEs: versions 1, 3 and 4, augmentations z, L, P, R, S, B and G,
  every DW_EH_PE pointer form but text- and function-relative.
- Every DWARF 5 call frame instruction, DW_CFA_GNU_args_size,
  DW_CFA_GNU_negative_offset_extended and AArch64's negate_ra_state.
- DWARF expressions for CFA and register rules, bounded in stack and steps.
- The `.eh_frame_hdr` binary search, and a scan of `.eh_frame` without it.
- A frame cursor for x86-64, AArch64 and RV32: trap frames, args_size, a frame bound.
- Two-phase raise, resume, resume-or-rethrow, forced unwind and backtrace.
- The level I `_Unwind_*` ABI over the running image's tables (no-OS builds).

API: `vtr/unwind/table.hpp` (`tables`, `find_fde`), `vtr/unwind/frame.hpp` (`cursor`,
`basic_context`), `vtr/unwind/raise.hpp` (`engine`, `exception_header`, `reason`,
`action`), `vtr/unwind/abi.hpp` (`_Unwind_RaiseException` and the rest),
`vtr/unwind/image.hpp` (`image_tables`), `vtr/unwind/arch.hpp` (`x86_64`, `aarch64`,
`riscv32`, `registers`).

```cpp
const vtr::unwind::tables<std::uint64_t> t{{hdr_bytes, hdr_address}, {frame_bytes, frame_address}};
const vtr::unwind::bounded_memory<std::uint64_t> stack{{stack_bytes, stack_address}};
vtr::unwind::cursor<vtr::unwind::x86_64, decltype(stack)> c(t, stack, registers);
while (c.locate().value_or(false) && c.step()) {
  use(c.context().regs.pc);  // each caller's return address
}
```

Example: `examples/unwind_example.cpp` (the rows of a prologue, and one step up a stack).

Standards: DWARF 5 (section 6.4, call frame information; 2.5, expressions); Linux
Standard Base Core 5.0 (10.5 and 10.6, `.eh_frame` and `.eh_frame_hdr`); Itanium C++
ABI exception handling (level I, 1.1 to 1.6); the x86-64 System V, AArch64 (AAPCS64)
and RISC-V (ilp32) psABIs' DWARF register numbers.

Untrusted input: the unwind tables an image carries and the stack it walks, which a
corrupted image or stack makes arbitrary; fuzzed by `unwind_cfi_fuzz`.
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
- `include/vtr/unwind/abi.hpp`: the level I `_Unwind_*` declarations.
- `include/vtr/unwind/image.hpp`: the running image's tables.
- `include/vtr/unwind/testing/builder.hpp`: hand-written tables and stacks for tests,
  the fuzz seeds and the benchmark (hosted).
- `src/abi.cpp`: the level I entry points (no-OS x86-64, AArch64, RV32).
- `src/image_tables.cpp`: the tables through the linker script's symbols.

## Ownership, cancellation, allocation
Nothing allocates, throws or holds state between calls. A `cursor` or `engine` borrows
its `tables` and memory policy, which must outlive it; the table bytes are read in
place. The ABI entry points keep their working state on the raising thread's stack and
abandon it when they install a landing pad. The `exception_header` is the language
runtime's; the unwinder writes only `private_1` and `private_2`. Single core: one raise
at a time per stack, no shared state.

### Errors
Every parse and walk returns `std::expected<..., error>` (`truncated`, `malformed`,
`unsupported`, `limit`, `no_entry`, `memory`, `bad_register`): the tables are input, and
a corrupt one is an outcome, not a panic (decision 0096 item 4). The engine maps them to
the ABI's reason codes: a failure in the search phase is `fatal_phase1_error`, in the
cleanup phase `fatal_phase2_error`; a pc no FDE covers is the end of the stack.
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
  r11, AArch64 x16 and x17, RV32 t5 and t6), none of them an exception-data register.

## Not supported
- ARM EHABI (`.ARM.exidx`): Cortex-M images carry those tables, unread until 13j's E5.
- AArch64 pointer authentication: a frame whose return address is signed
  (negate_ra_state) fails its step with `unsupported`; no image here signs.
- Text- and function-relative and aligned pointer encodings, DW_OP_regN,
  DW_OP_call_frame_cfa and typed or TLS expression operations: `unsupported`.
- Floating-point and vector registers beyond AArch64's d8 to d15: not tracked.

## Verification
Host tests on every architecture over hand-written tables (`tests/unwind_*_test.cpp`):
LEB128 and pointer forms, CIE and FDE parsing with every malformed, truncated and
unsupported case, every call frame instruction, every expression operation and bound,
the search table and the scan, walks on x86-64, AArch64 and RV32 stacks (trap frames,
expression rules, loops and broken loads), and the two-phase engine with a scripted
personality (raise, resume, forced unwind, backtrace, every fatal path).
`hal/x86_64`'s `x86_64_unwind_frames_test` walks the host test binary's own
compiler-emitted tables and resumes a caller with its callee-saved values intact and the
word below its stack pointer unwritten; `tools/tests/test_unwind_restore.py` checks that
every architecture's restore switches the stack pointer last and then only jumps.
`unwind_frames_qemu` (`tests/freestanding/unwind_frames.cpp`) boots on kvm-x86_64,
qemu-aarch64, qemu-aarch64-kernel and qemu-riscv32: a backtrace, a two-phase raise
through compiler-emitted landing pads to a catch(...), a forced unwind and an unhandled
raise, on real frames, through `cxxabi`'s personality routine (which the image's C++
throw cases also exercise). `unwind_cfi_fuzz` replays its seeds in ctest. Mutations in
`tests/mutations.json` (the `hal/` save and restore and `src/abi.cpp` with the QEMU test
as oracle): all killed but one, the search table's count bound, which a 64-bit host
cannot reach (the reader's bounds refuse the same read; it guards 32-bit `size_t`).

## Benchmarks
Not measured: `unwind_bench` (FDE search through `.eh_frame_hdr` and by scan, row
computation, and one step to a caller) runs as `unwind_bench_smoke`, but the measurement lock has not yet granted it
a quiet machine; the open sub-item under phase 13j's E3 tracks the numbers.
