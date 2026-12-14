// The register files the unwinders restore, one descriptor per architecture, and the
// register context they work on (decision 0096 item 2). `VTR_UNWIND_DWARF` or
// `VTR_UNWIND_EHABI` names the unwinder an image's target uses.
//
// A descriptor names the machine word, the DWARF register numbers the unwinder tracks
// (each maps to one column of `registers<Arch>`), the stack pointer's number and the two
// registers a landing pad receives the exception in. Sources: the x86-64 psABI 1.0
// (figure 3.36, DWARF register numbers; section 3.2.1, callee-saved registers), the
// AArch64 DWARF ABI (aadwarf64, section 4.1) and AAPCS64 (6.1.1: x19-x28, x29, x30 and
// the low 64 bits of v8-v15 are preserved), the RISC-V ELF psABI (DWARF register
// numbers; the ilp32 calling convention preserves s0-s11 and has no floating-point
// registers in its frames), the AAPCS for 32-bit Arm (IHI 0042, 6.1.1: r4-r11 are
// preserved; the EHABI's core register numbers, IHI 0038 7.5, are the r numbers).
//
// The descriptors are plain data, so the CFI parser and the row interpreter are tested on
// any host for every architecture (hand-written CFI); `native_arch` is the one an image
// runs, and the only one whose registers the save and restore pair in `hal/` moves.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace vtr::unwind {

// The x86-64 System V register file: rax, rdx, rcx, rbx, rsi, rdi, rbp, rsp, r8 to r15
// (DWARF 0 to 15) and the return address column, 16. Every column is its DWARF number.
struct x86_64 {
  using word = std::uint64_t;
  static constexpr std::size_t columns = 17;
  static constexpr std::size_t stack_pointer = 7;
  // The DWARF register compilers name as the return address column (the psABI's).
  static constexpr std::size_t return_address = 16;
  // rax and rdx carry the exception and the selector into a landing pad.
  static constexpr std::array<std::size_t, 2> exception_data{0, 1};
  // Whether DW_CFA 0x2d is AArch64's negate_ra_state (else SPARC's window save).
  static constexpr bool return_address_signing = false;
  // The column a DWARF register number is kept in, or `columns` when it is not tracked.
  static constexpr std::size_t column(std::uint64_t dwarf) noexcept {
    return dwarf < columns ? static_cast<std::size_t>(dwarf) : columns;
  }
};

// The AArch64 register file: x0 to x30 and sp (DWARF 0 to 31, columns 0 to 31), and the
// callee-saved d8 to d15 (DWARF 72 to 79, columns 32 to 39). The return address column
// is x30.
struct aarch64 {
  using word = std::uint64_t;
  static constexpr std::size_t columns = 40;
  static constexpr std::size_t stack_pointer = 31;
  static constexpr std::size_t return_address = 30;
  static constexpr std::array<std::size_t, 2> exception_data{0, 1};
  static constexpr bool return_address_signing = true;
  static constexpr std::size_t column(std::uint64_t dwarf) noexcept {
    if (dwarf < 32) {
      return static_cast<std::size_t>(dwarf);
    }
    if (dwarf >= 72 && dwarf < 80) {
      return static_cast<std::size_t>(dwarf - 72 + 32);
    }
    return columns;
  }
};

// The RV32 integer register file, x0 to x31 (DWARF 0 to 31). The return address column
// is x1 (ra); a0 and a1 carry the exception and the selector.
struct riscv32 {
  using word = std::uint32_t;
  static constexpr std::size_t columns = 32;
  static constexpr std::size_t stack_pointer = 2;
  static constexpr std::size_t return_address = 1;
  static constexpr std::array<std::size_t, 2> exception_data{10, 11};
  static constexpr bool return_address_signing = false;
  static constexpr std::size_t column(std::uint64_t dwarf) noexcept {
    return dwarf < columns ? static_cast<std::size_t>(dwarf) : columns;
  }
};

// The 32-bit Arm core registers an EHABI unwinder keeps (IHI 0038, 7.5, the virtual
// register set's core class): r0 to r14 in columns 0 to 14; r15, the pc, is
// `registers::pc`. Its numbers are the AAPCS's (and DWARF's for Arm). r13 is sp, r14 the
// link register; r0 and r1 carry the exception and the selector into a landing pad. The
// tables are EHABI's (ehabi.hpp), not DWARF CFI. Every pc a Thumb-only core (Cortex-M)
// holds has bit 0 set, as a return address in lr does.
struct arm {
  using word = std::uint32_t;
  static constexpr std::size_t columns = 15;
  static constexpr std::size_t stack_pointer = 13;
  static constexpr std::size_t return_address = 14;
  static constexpr std::size_t program_counter = 15; // the register number of `pc`
  static constexpr std::array<std::size_t, 2> exception_data{0, 1};
  static constexpr bool return_address_signing = false;
  static constexpr std::size_t column(std::uint64_t number) noexcept {
    return number < columns ? static_cast<std::size_t>(number) : columns;
  }
};

// One frame's registers: a value per column, then the frame's program counter (the
// address it resumes at, which for every frame but a signal frame is a return address).
// The save and restore pair in `hal/` reads and writes this layout: `value[i]` at
// `i * sizeof(word)`, `pc` at `columns * sizeof(word)`.
template <class Arch>
struct registers {
  using word = typename Arch::word;
  std::array<word, Arch::columns> value{};
  word pc = 0;
};

// VTR_UNWIND_DWARF: the image unwinds by DWARF CFI (x86-64, AArch64, RV32);
// VTR_UNWIND_EHABI: by the Arm EHABI's index tables (32-bit Arm: Cortex-M). Neither on
// any other target, where only the portable templates are built.
#if defined(__x86_64__) || defined(__aarch64__) || (defined(__riscv) && __riscv_xlen == 32)
#define VTR_UNWIND_DWARF 1
#elif defined(__arm__) && defined(__ARM_EABI__)
#define VTR_UNWIND_EHABI 1
#endif

#if defined(__x86_64__)
using native_arch = x86_64;
#elif defined(__aarch64__)
using native_arch = aarch64;
#elif defined(__riscv) && __riscv_xlen == 32
using native_arch = riscv32;
#elif defined(VTR_UNWIND_EHABI)
using native_arch = arm;
#endif

} // namespace vtr::unwind

#if defined(VTR_UNWIND_DWARF) || defined(VTR_UNWIND_EHABI)
// The register save and restore pair, assembly in the architecture's `hal/` component
// (hal/x86_64, hal/aarch64, hal/riscv, hal/cortex_m: src/unwind_registers.cpp).
extern "C" {
// Stores the caller's callee-saved registers, its stack pointer as it is after this call
// returns, and the return address as `pc`: the registers of the calling frame at its
// call site. The other columns hold the values they had at the call.
void vtr_unwind_capture(vtr::unwind::registers<vtr::unwind::native_arch>* out) noexcept;
// Loads every column, sets the stack pointer and jumps to `pc`; never returns. The frame
// that called it is abandoned. Not `noexcept`: control leaves its callers as a throw
// does, and a caller built with exceptions must keep its frame unwindable (abi.hpp).
[[noreturn]] void vtr_unwind_restore(const vtr::unwind::registers<vtr::unwind::native_arch>* from);
#if defined(VTR_UNWIND_EHABI)
// The process stack pointer (PSP), for a backtrace crossing an exception frame stacked on
// it (ehabi_exception.hpp); read live, so valid only inside the handler that is walking.
std::uint32_t vtr_unwind_process_stack() noexcept;
#endif
}
#endif
