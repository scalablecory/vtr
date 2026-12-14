// The register save and restore the unwinder runs on (vtr/unwind/arch.hpp,
// `vtr_unwind_capture` and `vtr_unwind_restore`; decision 0096 item 2), for the System V
// x86-64 ABI. The layout is `registers<x86_64>`: the 17 DWARF columns (rax, rdx, rcx,
// rbx, rsi, rdi, rbp, rsp, r8 to r15, the return address) at 8 bytes each, then the pc.
//
// capture: the registers as they will be when it returns to its caller: rsp past the
// return address, pc the return address. The other registers are as at the call (a
// leaf: nothing is clobbered but the memory written).
//
// restore: loads every column and jumps to the pc, on the stack the record names. The pc
// is pushed below that stack's pointer and popped by `ret`, so the word below the
// target's rsp is overwritten: it belongs to the frame being abandoned. Built in the
// freestanding x86-64 library and on an x86-64 host (the real-frame test).
// NOLINTBEGIN(hicpp-no-assembler)
asm(R"(
  .text
  .globl vtr_unwind_capture
  .type vtr_unwind_capture, @function
vtr_unwind_capture:
  .cfi_startproc
  movq %rax, 0(%rdi)
  movq %rdx, 8(%rdi)
  movq %rcx, 16(%rdi)
  movq %rbx, 24(%rdi)
  movq %rsi, 32(%rdi)
  movq %rdi, 40(%rdi)
  movq %rbp, 48(%rdi)
  leaq 8(%rsp), %rax
  movq %rax, 56(%rdi)
  movq %r8, 64(%rdi)
  movq %r9, 72(%rdi)
  movq %r10, 80(%rdi)
  movq %r11, 88(%rdi)
  movq %r12, 96(%rdi)
  movq %r13, 104(%rdi)
  movq %r14, 112(%rdi)
  movq %r15, 120(%rdi)
  movq (%rsp), %rax
  movq %rax, 128(%rdi)
  movq %rax, 136(%rdi)
  movq 0(%rdi), %rax
  ret
  .cfi_endproc
  .size vtr_unwind_capture, . - vtr_unwind_capture

  .globl vtr_unwind_restore
  .type vtr_unwind_restore, @function
vtr_unwind_restore:
  .cfi_startproc
  movq 0(%rdi), %rax
  movq 8(%rdi), %rdx
  movq 16(%rdi), %rcx
  movq 24(%rdi), %rbx
  movq 32(%rdi), %rsi
  movq 48(%rdi), %rbp
  movq 64(%rdi), %r8
  movq 72(%rdi), %r9
  movq 80(%rdi), %r10
  movq 88(%rdi), %r11
  movq 96(%rdi), %r12
  movq 104(%rdi), %r13
  movq 112(%rdi), %r14
  movq 120(%rdi), %r15
  movq 56(%rdi), %rsp
  pushq 136(%rdi)
  movq 40(%rdi), %rdi
  ret
  .cfi_endproc
  .size vtr_unwind_restore, . - vtr_unwind_restore
)");
// NOLINTEND(hicpp-no-assembler)
