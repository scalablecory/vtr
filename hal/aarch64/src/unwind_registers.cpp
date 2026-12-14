// The register save and restore the unwinder runs on (vtr/unwind/arch.hpp,
// `vtr_unwind_capture` and `vtr_unwind_restore`; decision 0096 item 2), for AAPCS64. The
// layout is `registers<aarch64>`: x0 to x30 and sp (columns 0 to 31), d8 to d15 (columns
// 32 to 39), 8 bytes each, then the pc.
//
// capture: the registers as they will be when it returns to its caller: pc is the
// return address (x30), sp is unchanged (a call pushes nothing). A leaf: nothing is
// clobbered but x1, which is stored first.
//
// restore: loads every column but x16 and x17 (IP0 and IP1, which no landing pad expects
// to hold a value), the sp value into x17 and the pc into x16, sets sp last and branches
// through x16. No instruction after the sp switch reads the record, so an interrupt
// taken on the target stack in that window cannot change what is installed
// (tools/tests/test_unwind_restore.py checks the order). Built in the freestanding
// AArch64 library.
// NOLINTBEGIN(hicpp-no-assembler)
asm(R"(
  .text
  .globl vtr_unwind_capture
  .type vtr_unwind_capture, %function
vtr_unwind_capture:
  .cfi_startproc
  stp x0, x1, [x0, #0]
  stp x2, x3, [x0, #16]
  stp x4, x5, [x0, #32]
  stp x6, x7, [x0, #48]
  stp x8, x9, [x0, #64]
  stp x10, x11, [x0, #80]
  stp x12, x13, [x0, #96]
  stp x14, x15, [x0, #112]
  stp x16, x17, [x0, #128]
  stp x18, x19, [x0, #144]
  stp x20, x21, [x0, #160]
  stp x22, x23, [x0, #176]
  stp x24, x25, [x0, #192]
  stp x26, x27, [x0, #208]
  stp x28, x29, [x0, #224]
  mov x1, sp
  stp x30, x1, [x0, #240]
  stp d8, d9, [x0, #256]
  stp d10, d11, [x0, #272]
  stp d12, d13, [x0, #288]
  stp d14, d15, [x0, #304]
  str x30, [x0, #320]
  ldr x1, [x0, #8]
  ret
  .cfi_endproc
  .size vtr_unwind_capture, . - vtr_unwind_capture

  .globl vtr_unwind_restore
  .type vtr_unwind_restore, %function
vtr_unwind_restore:
  .cfi_startproc
  ldp d8, d9, [x0, #256]
  ldp d10, d11, [x0, #272]
  ldp d12, d13, [x0, #288]
  ldp d14, d15, [x0, #304]
  ldp x2, x3, [x0, #16]
  ldp x4, x5, [x0, #32]
  ldp x6, x7, [x0, #48]
  ldp x8, x9, [x0, #64]
  ldp x10, x11, [x0, #80]
  ldp x12, x13, [x0, #96]
  ldp x14, x15, [x0, #112]
  ldp x18, x19, [x0, #144]
  ldp x20, x21, [x0, #160]
  ldp x22, x23, [x0, #176]
  ldp x24, x25, [x0, #192]
  ldp x26, x27, [x0, #208]
  ldp x28, x29, [x0, #224]
  ldp x30, x17, [x0, #240]
  ldr x16, [x0, #320]
  ldp x0, x1, [x0, #0]
  mov sp, x17
  br x16
  .cfi_endproc
  .size vtr_unwind_restore, . - vtr_unwind_restore
)");
// NOLINTEND(hicpp-no-assembler)
