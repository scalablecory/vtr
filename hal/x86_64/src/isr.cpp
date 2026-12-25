// Interrupt entry. Compiled with -mgeneral-regs-only: the stubs save only general-purpose
// registers, so nothing on the interrupt path may touch SSE state. Exceptions are fatal and
// may call into ordinary code. Clang rejects libstdc++ headers under -mgeneral-regs-only
// (they declare long double functions), so this file includes only isr_dispatch.hpp (with
// cpu.hpp and vectors.hpp), and reaches the interrupt sink through its raw pending word.
#include "isr_dispatch.hpp"

// 256 stubs, 16 bytes apart. Vectors with a CPU-pushed error code skip the dummy push.
asm(R"(
  .text
  .balign 16
  .globl vtr_isr_stubs
vtr_isr_stubs:
  .set vec, 0
  .rept 256
  .balign 16
  .if (vec == 8) || ((vec >= 10) && (vec <= 14)) || (vec == 17) || (vec == 21) || (vec == 29) || (vec == 30)
  .else
  pushq $0
  .endif
  pushq $vec
  jmp vtr_isr_common
  .set vec, vec + 1
  .endr

vtr_isr_common:
  pushq %rax
  pushq %rbx
  pushq %rcx
  pushq %rdx
  pushq %rsi
  pushq %rdi
  pushq %rbp
  pushq %r8
  pushq %r9
  pushq %r10
  pushq %r11
  pushq %r12
  pushq %r13
  pushq %r14
  pushq %r15
  movq %rsp, %rdi
  cld
  .globl vtr_isr_call
vtr_isr_call:                 # interrupted_frames.cpp describes the stack at this call
  call vtr_isr_route
  popq %r15
  popq %r14
  popq %r13
  popq %r12
  popq %r11
  popq %r10
  popq %r9
  popq %r8
  popq %rbp
  popq %rdi
  popq %rsi
  popq %rdx
  popq %rcx
  popq %rbx
  popq %rax
  addq $16, %rsp
  iretq
)");

namespace vtr::x86_64::detail {

extern "C" void vtr_isr_dispatch(interrupt_frame* f) noexcept { dispatch(f, x2apic_eoi{}); }

// What the stubs call: the dispatch above, unless the image defines its own route
// (interrupt_hook.hpp), which runs the image's hook and then calls the dispatch, or links
// isr_xapic.cpp's. A weak alias, so an image with neither has the same code as with a
// direct call.
extern "C" [[gnu::weak, gnu::alias("vtr_isr_dispatch")]] void
vtr_isr_route(interrupt_frame* f) noexcept;

} // namespace vtr::x86_64::detail
