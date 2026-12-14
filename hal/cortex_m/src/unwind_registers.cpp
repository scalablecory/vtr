// The register save and restore the unwinder runs on (vtr/unwind/arch.hpp,
// `vtr_unwind_capture`, `vtr_unwind_restore` and `vtr_unwind_process_stack`; decision
// 0096 item 2), for Thumb-2 on
// ARMv7-M and ARMv8-M Mainline with the soft-float AAPCS (no floating-point registers in
// a frame). The layout is `registers<arm>`: r0 to r14 (columns 0 to 14) at 4 bytes each,
// then the pc.
//
// capture: the registers as they will be when it returns to its caller: pc is the return
// address (lr, its Thumb bit set), sp is unchanged. A leaf: nothing is clobbered. STM
// stores r0 (the record's pointer) as it was, the base being in the list without
// writeback.
//
// restore: loads the pc into r12 (setting the Thumb bit: an M-profile core faults on a
// branch to an even address), the sp value into lr, r2 to r11 in pairs, then r1 and r0
// (the record's pointer) last of the record; then sets sp and branches through r12. r12
// and lr are not restored: both are scratch at a call site, where every landing pad and
// resumed frame is. No instruction after the sp switch reads the record, so an interrupt
// taken on the target stack in that window cannot change what is installed
// (tools/tests/test_unwind_restore.py checks the order).
//
// process_stack: PSP, for a backtrace that crosses an exception frame stacked on it
// (vtr/unwind/ehabi_exception.hpp).
//
// Each has an index entry (.fnstart, .fnend: the compact model's "finish"), as the
// post-link check requires of every function. Built in the freestanding Cortex-M library.
// NOLINTBEGIN(hicpp-no-assembler)
asm(R"(
  .text
  .syntax unified
  .thumb
  .p2align 1
  .globl vtr_unwind_capture
  .type vtr_unwind_capture, %function
  .thumb_func
vtr_unwind_capture:
  .fnstart
  stm r0, {r0-r12}
  str sp, [r0, #52]
  str lr, [r0, #56]
  str lr, [r0, #60]
  bx lr
  .fnend
  .size vtr_unwind_capture, . - vtr_unwind_capture

  .p2align 1
  .globl vtr_unwind_restore
  .type vtr_unwind_restore, %function
  .thumb_func
vtr_unwind_restore:
  .fnstart
  ldr r12, [r0, #60]
  orr r12, r12, #1
  ldr lr, [r0, #52]
  ldrd r2, r3, [r0, #8]
  ldrd r4, r5, [r0, #16]
  ldrd r6, r7, [r0, #24]
  ldrd r8, r9, [r0, #32]
  ldrd r10, r11, [r0, #40]
  ldr r1, [r0, #4]
  ldr r0, [r0]
  mov sp, lr
  bx r12
  .fnend
  .size vtr_unwind_restore, . - vtr_unwind_restore

  .p2align 1
  .globl vtr_unwind_process_stack
  .type vtr_unwind_process_stack, %function
  .thumb_func
vtr_unwind_process_stack:
  .fnstart
  mrs r0, psp
  bx lr
  .fnend
  .size vtr_unwind_process_stack, . - vtr_unwind_process_stack
)");
// NOLINTEND(hicpp-no-assembler)
