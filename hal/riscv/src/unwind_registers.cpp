// The register save and restore the unwinder runs on (vtr/unwind/arch.hpp,
// `vtr_unwind_capture` and `vtr_unwind_restore`; decision 0096 item 2), for the RV32
// ilp32 ABI (no floating-point registers). The layout is `registers<riscv32>`: x0 to x31
// (columns 0 to 31) at 4 bytes each, then the pc.
//
// capture: the registers as they will be when it returns to its caller: pc is the
// return address (ra), sp is unchanged. A leaf: nothing is clobbered.
//
// restore: loads every column but t5 and t6 (x30, x31: temporaries no landing pad expects
// to hold a value), the sp value into t5 and the pc into t6, a0 (the record's pointer)
// last of the record, then sets sp and jumps through t6. No instruction after the sp
// switch reads the record, so an interrupt taken on the target stack in that window
// cannot change what is installed (tools/tests/test_unwind_restore.py checks the order).
// Built in the freestanding RV32 library.
// NOLINTBEGIN(hicpp-no-assembler)
asm(R"(
  .text
  .globl vtr_unwind_capture
  .type vtr_unwind_capture, @function
vtr_unwind_capture:
  .cfi_startproc
  sw x0, 0(a0)
  sw x1, 4(a0)
  sw x2, 8(a0)
  sw x3, 12(a0)
  sw x4, 16(a0)
  sw x5, 20(a0)
  sw x6, 24(a0)
  sw x7, 28(a0)
  sw x8, 32(a0)
  sw x9, 36(a0)
  sw x10, 40(a0)
  sw x11, 44(a0)
  sw x12, 48(a0)
  sw x13, 52(a0)
  sw x14, 56(a0)
  sw x15, 60(a0)
  sw x16, 64(a0)
  sw x17, 68(a0)
  sw x18, 72(a0)
  sw x19, 76(a0)
  sw x20, 80(a0)
  sw x21, 84(a0)
  sw x22, 88(a0)
  sw x23, 92(a0)
  sw x24, 96(a0)
  sw x25, 100(a0)
  sw x26, 104(a0)
  sw x27, 108(a0)
  sw x28, 112(a0)
  sw x29, 116(a0)
  sw x30, 120(a0)
  sw x31, 124(a0)
  sw ra, 128(a0)
  ret
  .cfi_endproc
  .size vtr_unwind_capture, . - vtr_unwind_capture

  .globl vtr_unwind_restore
  .type vtr_unwind_restore, @function
vtr_unwind_restore:
  .cfi_startproc
  lw x1, 4(a0)
  lw x3, 12(a0)
  lw x4, 16(a0)
  lw x5, 20(a0)
  lw x6, 24(a0)
  lw x7, 28(a0)
  lw x8, 32(a0)
  lw x9, 36(a0)
  lw x11, 44(a0)
  lw x12, 48(a0)
  lw x13, 52(a0)
  lw x14, 56(a0)
  lw x15, 60(a0)
  lw x16, 64(a0)
  lw x17, 68(a0)
  lw x18, 72(a0)
  lw x19, 76(a0)
  lw x20, 80(a0)
  lw x21, 84(a0)
  lw x22, 88(a0)
  lw x23, 92(a0)
  lw x24, 96(a0)
  lw x25, 100(a0)
  lw x26, 104(a0)
  lw x27, 108(a0)
  lw x28, 112(a0)
  lw x29, 116(a0)
  lw x30, 8(a0)
  lw x31, 128(a0)
  lw x10, 40(a0)
  mv sp, x30
  jr x31
  .cfi_endproc
  .size vtr_unwind_restore, . - vtr_unwind_restore
)");
// NOLINTEND(hicpp-no-assembler)
