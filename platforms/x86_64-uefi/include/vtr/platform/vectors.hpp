// Interrupt vectors and the interrupt stub's frame layout: the one definition shared by
// the interrupt entry (isr.cpp, compiled with -mgeneral-regs-only, which cannot include
// libstdc++ headers beyond <cstdint>), the machine setup and platform.hpp. Include nothing
// else here.
#pragma once

#include <cstdint>

namespace vtr::platform {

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
} // namespace detail

} // namespace vtr::platform
