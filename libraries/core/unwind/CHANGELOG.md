# Changelog: unwind

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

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
