// Interrupt entry. Compiled with -mgeneral-regs-only: the stubs save only general-purpose
// registers, so nothing on the interrupt path may touch SSE state. Exceptions are fatal and
// may call into ordinary code. Clang rejects libstdc++ headers under -mgeneral-regs-only
// (they declare long double functions), so this file includes nothing beyond cpu.hpp and
// vectors.hpp, and reaches the interrupt sink through its raw pending word.
#include <cstdint>
#include <vtr/x86_64/cpu.hpp>
#include <vtr/x86_64/vectors.hpp>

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

[[noreturn]] void fatal_exception(const interrupt_frame& f, std::uint64_t cr2) noexcept;

namespace {
constexpr std::uint32_t x2apic_eoi = 0x80b;
inline void eoi() noexcept { cpu::wrmsr(x2apic_eoi, 0); }
} // namespace

extern "C" void vtr_isr_dispatch(interrupt_frame* f) noexcept {
  const auto v = f->vector;
  if (v < 32)
    fatal_exception(*f, cpu::read_cr2());
  // This core's counters and sink (an interrupt is taken on the core it targets).
  core_block* const b = this_core_block();
  if (v == timer_vector) {
    ++b->timer_interrupts; // the wakeup from hlt is the point; the loop fires timers
    eoi();
    return;
  }
  if (v >= msi_vector_base && v < msi_vector_base + msi_lines) {
    ++b->device_interrupts;
    if (b->pending_word)
      __atomic_fetch_or(b->pending_word, std::uint64_t{1} << (v - msi_vector_base),
                        __ATOMIC_RELEASE);
    eoi();
    return;
  }
  if (v == spurious_vector)
    return; // spurious: no EOI
  eoi();
}

// What the stubs call: the dispatch above, unless the image defines its own route
// (interrupt_hook.hpp), which runs the image's hook and then calls the dispatch. A weak
// alias, so an image without a hook has the same code as with a direct call.
extern "C" [[gnu::weak, gnu::alias("vtr_isr_dispatch")]] void
vtr_isr_route(interrupt_frame* f) noexcept;

} // namespace vtr::x86_64::detail
