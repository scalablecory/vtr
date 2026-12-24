// vtr_model_switch, the model scheduler's context switch (model_scheduler.hpp): saves the
// callee-saved registers on the running stack, stores its stack pointer in *from, and resumes
// the stack `to`, whose top holds the registers of an earlier switch or of
// vtr::testing::model::fiber_start's first frame. Unlike swapcontext it leaves the signal mask
// alone, so a switch takes no system call. Floating-point control state is not switched: no
// model thread changes it.
#if defined(__x86_64__) && !defined(_WIN32)
// The System V callee-saved registers: rbx, rbp, r12 to r15. Layout, from the saved stack
// pointer up: r15 r14 r13 r12 rbx rbp, then the address to return to.
asm(R"(
  .text
  .globl vtr_model_switch
  .type vtr_model_switch, @function
vtr_model_switch:
  pushq %rbp
  pushq %rbx
  pushq %r12
  pushq %r13
  pushq %r14
  pushq %r15
  movq %rsp, (%rdi)
  movq %rsi, %rsp
  popq %r15
  popq %r14
  popq %r13
  popq %r12
  popq %rbx
  popq %rbp
  ret
  .size vtr_model_switch, .-vtr_model_switch
)");
#elif defined(__aarch64__) && !defined(_WIN32)
// AAPCS64's callee-saved registers: x19 to x28, the frame pointer x29, the link register x30
// (where the ret goes) and the low halves of v8 to v15. Layout, from the saved stack pointer
// up: x19 to x30 in pairs, then d8 to d15; 160 bytes, keeping the stack 16-byte aligned.
asm(R"(
  .text
  .globl vtr_model_switch
  .type vtr_model_switch, %function
vtr_model_switch:
  sub sp, sp, #160
  stp x19, x20, [sp, #0]
  stp x21, x22, [sp, #16]
  stp x23, x24, [sp, #32]
  stp x25, x26, [sp, #48]
  stp x27, x28, [sp, #64]
  stp x29, x30, [sp, #80]
  stp d8, d9, [sp, #96]
  stp d10, d11, [sp, #112]
  stp d12, d13, [sp, #128]
  stp d14, d15, [sp, #144]
  mov x9, sp
  str x9, [x0]
  mov sp, x1
  ldp x19, x20, [sp, #0]
  ldp x21, x22, [sp, #16]
  ldp x23, x24, [sp, #32]
  ldp x25, x26, [sp, #48]
  ldp x27, x28, [sp, #64]
  ldp x29, x30, [sp, #80]
  ldp d8, d9, [sp, #96]
  ldp d10, d11, [sp, #112]
  ldp d12, d13, [sp, #128]
  ldp d14, d15, [sp, #144]
  add sp, sp, #160
  ret
  .size vtr_model_switch, .-vtr_model_switch
)");
#endif
