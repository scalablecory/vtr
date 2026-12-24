// Interrupt vectors and the interrupt stub's frame layout: the one definition shared by
// the interrupt entry (isr.cpp, compiled with -mgeneral-regs-only, which cannot include
// libstdc++ headers beyond <cstdint>), the machine setup and x86_64.hpp. Include nothing
// else here.
#pragma once

#include <cstdint>

namespace vtr::x86_64 {

inline constexpr unsigned timer_vector = 32;
// MSI vectors start here; line L of the interrupt sink is vector msi_vector_base + L.
inline constexpr unsigned msi_vector_base = 48;
inline constexpr unsigned msi_lines = 64; // exec::interrupt_source::max_lines (machine.cpp)
inline constexpr unsigned spurious_vector = 0xff;
static_assert(timer_vector < msi_vector_base && msi_vector_base + msi_lines <= spurious_vector);

namespace detail {
// What the stubs in isr.cpp push, from the stack pointer up: the general registers in the
// reverse of their push order, the vector and error code (a dummy 0 for vectors without
// one), then the CPU's frame.
struct interrupt_frame {
  std::uint64_t r15, r14, r13, r12, r11, r10, r9, r8, rbp, rdi, rsi, rdx, rcx, rbx, rax;
  std::uint64_t vector, error;
  std::uint64_t rip, cs, rflags, rsp, ss;
};
static_assert(sizeof(interrupt_frame) == 22 * 8);
// vtr_isr_common pushes 15 registers and drops 16 bytes (vector, error) before iretq.
static_assert(__builtin_offsetof(interrupt_frame, vector) == 15 * 8);
static_assert(__builtin_offsetof(interrupt_frame, rip) == 17 * 8);

// One per core, at the core's GS base (IA32_GS_BASE): what the interrupt entry and the
// per-core services (the interrupt sink, MSI address, idle wait, counters, the stack-guard
// diagnosis) use. The boot core's is in machine.cpp; a started core's is in the memory
// start_cores was given (decision 0037). Only its own core writes it.
struct core_block {
  core_block* self = nullptr;            // %gs:0, so one load finds the block
  std::uint64_t* pending_word = nullptr; // the interrupt sink's pending bits, or null
  std::uint64_t timer_interrupts = 0;
  std::uint64_t device_interrupts = 0;
  // The tick the timer's register was last given by the core's idle source, the only code
  // that arms it while a loop runs: idle_source's TSC tick, or that of another's timer. 0
  // once the timer's interrupt was taken, which its handler stores, and before the first
  // (deadline.hpp).
  volatile std::uint64_t timer_armed = 0;
  void* sink = nullptr; // exec::interrupt_source*
  std::uint64_t msi_address = 0xfee00000;
  std::uint64_t stack_guard = 0; // the unmapped page below this core's stack
  std::uint64_t stack_bytes = 0;
  std::uint32_t apic_id = 0;
  std::uint32_t index = 0; // 0 for the boot core
};
// This core's block. Valid once setup_cpu (boot core) or the core's start has set the GS
// base; never changes after.
inline core_block* this_core_block() noexcept {
  core_block* b;
  asm volatile("mov %%gs:0, %0" : "=r"(b));
  return b;
}
} // namespace detail

} // namespace vtr::x86_64
