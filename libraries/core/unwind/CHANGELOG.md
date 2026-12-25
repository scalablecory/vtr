# Changelog: unwind

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A backtrace from an interrupt or a fault goes on into the interrupted code on x86-64,
  AArch64 and RV32 too, in an image that calls `vtr::platform::print_trace()`, new, or
  whose crash prints its callers (decision 0257 items 12 to 15). Hazard: the callers of
  interrupted code can be wrong on AArch64, as on Cortex-M; the trace marks them.
- A usage guide (`USAGE.md`), with a program that prints a trace and crashes
  (`guides_panic_qemu`).
- The EHABI backtrace crosses an EXC_RETURN into the interrupted code
  (`ehabi_exception.hpp`; `engine::locate` answers a `position`, `backtrace` takes an
  `exception_frames` policy, `context::interrupted` and `_Unwind_GetIPInfo` mark the
  interrupted pc). A raise, a cleanup, a resume and a forced unwind still end there, and
  a FNC_RETURN ends every walk.

- New, experimental: the DWARF unwinder of decision 0096 item 2. `.eh_frame` CIE and
  FDE parsing (versions 1, 3 and 4; augmentations z, L, P, R, S, B, G), the row
  interpreter for every DWARF 5 call frame instruction and the GNU and AArch64
  extensions compilers emit, DWARF expressions, the `.eh_frame_hdr` binary search with a
  scan fallback, a bounded frame cursor, and the two-phase raise, resume, forced unwind
  and backtrace of the Itanium C++ ABI's level I, for x86-64, AArch64 and RV32.
- The level I `_Unwind_*` entry points over the image's own tables in the no-OS builds
  of those three targets; the register save and restore are in `hal/x86_64`,
  `hal/aarch64` and `hal/riscv`.
- `unwind_cfi_fuzz` with compiler-emitted and hand-written seeds (`fuzz/seeds.py`).
- The cleanup phase and the forced walk refuse to install a landing pad above a frame
  that saved a register the descriptor does not track (`fatal_phase2_error`); the
  register restore switches the stack pointer last and then jumps, reading nothing after
  the switch and writing nothing below the target stack.
- The Arm EHABI unwinder (13j's E5) for the no-OS Cortex-M builds: the `.ARM.exidx`
  search, every compact and generic entry form, the unwinding instruction interpreter,
  the engine of a raise, resume, forced unwind and backtrace, `__aeabi_unwind_cpp_pr0`,
  `pr1` and `pr2`, and the `_Unwind_VRS_*` calls; the register save and restore are in
  `hal/cortex_m`. Unwinding ends at an EXC_RETURN or FNC_RETURN. `unwind_ehabi_fuzz`
  with compiler-emitted and hand-written seeds (`fuzz/ehabi_seeds.py`).
- The propagating entry points (`_Unwind_RaiseException`, `_Unwind_Resume`,
  `_Unwind_Resume_or_Rethrow`, `_Unwind_ForcedUnwind`) and `vtr_unwind_restore` are no
  longer `noexcept`, so GCC's Arm backend keeps their callee-saved saves.
- Every image links the unwinder (13j's E6, through `cmake/vtr-native.cmake`'s image
  helpers), and `src/ehabi_abi.cpp` no longer sets `-fexceptions` itself: every build
  has exceptions.
