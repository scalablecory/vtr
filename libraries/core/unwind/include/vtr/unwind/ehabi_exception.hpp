// Crossing an M-profile exception frame in a backtrace (ARMv8-M ARM, B3.19 to B3.21:
// exception entry, the stack frame and EXC_RETURN). When a handler's frame is unwound, its
// lr gives the pc an EXC_RETURN value: the code below was interrupted, and the hardware
// pushed that code's r0 to r3, r12, lr, pc and xPSR to the stack EXC_RETURN names. The
// unwinding tables say nothing of that frame; this reads it.
//
// The EXC_RETURN bits used: 2 (SPSEL), the frame is on the process stack (PSP), else on
// the main stack, where the handler's own sp, unwound to its entry, points at it; 4
// (FType), a basic frame of 8 words, else an extended one of 26 (the basic frame, s0 to
// s15, FPSCR and a reserved word). The stacked xPSR's bit 9 says the entry aligned the
// stack by one more word, above the frame. A value this does not cross is refused: one
// that is not an EXC_RETURN (FNC_RETURN, 0xfe in the top byte, and anything below), one
// with bit 1 set (reserved, 0 in every EXC_RETURN; 0xffffffff, the lr a reset leaves, has
// it), one with DCRS (bit 5) clear (r4 to r11 stacked below the frame, on a Secure
// exception from Non-secure code) and one with S (bit 6) clear (the frame is on a
// Non-secure stack, which a Secure image's sp does not name).
//
// The interrupted pc is where the code stopped, not a return address: its index entry is
// looked up at the pc itself (`context::interrupted`). Its unwinding instructions describe
// the function's body, so a frame interrupted inside its prologue or epilogue (before its
// saves are complete, or after they are undone) unwinds wrongly: the EHABI's tables are
// exact only at call sites. A backtrace past an interrupt is a diagnostic, not a proof.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>

#include <vtr/unwind/arch.hpp>

namespace vtr::unwind::ehabi {

using exception_word = arm::word;

// Whether `value` (a pc unwinding gave) is an EXC_RETURN (the top byte 0xff) or a
// FNC_RETURN (0xfe): either ends the tables' description of the stack.
constexpr bool exception_return(exception_word value) noexcept { return value >= 0xfe000000U; }

// Replaces `regs`, which stand at a handler's return (pc its EXC_RETURN value, sp where
// the exception entry left the main stack), with the registers of the code it
// interrupted: r0 to r3, r12, lr and pc from the stacked frame, sp past it. `process_sp`
// is the process stack pointer, read only for a frame on it. r4 to r11 are left: the
// handler's unwinding restored them as they were at the entry. False, with `regs`
// unchanged, for a value it does not cross or a frame `memory` refuses.
template <class Memory>
constexpr bool interrupted_frame(registers<arm>& regs, exception_word process_sp,
                                 const Memory& memory) noexcept {
  const exception_word exc_return = regs.pc;
  constexpr exception_word reserved = 1U << 1, process = 1U << 2, basic = 1U << 4,
                           default_stacking = 1U << 5, secure = 1U << 6;
  if ((exc_return >> 24) != 0xffU || (exc_return & reserved) != 0 ||
      (exc_return & default_stacking) == 0 || (exc_return & secure) == 0) {
    return false;
  }
  const exception_word base =
      (exc_return & process) != 0 ? process_sp : regs.value[arm::stack_pointer];
  // r0, r1, r2, r3, r12, lr, pc, xPSR, from the lowest address.
  constexpr std::size_t stacked_words = 8;
  exception_word stacked[stacked_words]{};
  for (std::size_t i = 0; i < stacked_words; ++i) {
    const auto v = memory.load(static_cast<exception_word>(base + 4 * i), 4);
    if (!v) {
      return false;
    }
    stacked[i] = static_cast<exception_word>(*v);
  }
  const exception_word frame_words = (exc_return & basic) != 0 ? 8 : 26;
  const exception_word realigned = (stacked[7] & (1U << 9)) != 0 ? 4 : 0;
  for (std::size_t r = 0; r < 4; ++r) {
    regs.value[r] = stacked[r];
  }
  regs.value[12] = stacked[4];
  regs.value[arm::return_address] = stacked[5];
  regs.pc = stacked[6] | 1U; // a Thumb pc, as every other frame's
  regs.value[arm::stack_pointer] = static_cast<exception_word>(base + 4 * frame_words + realigned);
  return true;
}

// What a backtrace asks to cross an exception frame: replaces the registers (pc an
// EXC_RETURN value) with the interrupted code's and answers true, or answers false and the
// walk ends there. The image's is `interrupted_frame` over its own stacks (src/ehabi_abi.cpp).
template <class F>
concept exception_frames = requires(const F& f, registers<arm>& regs) {
  { f(regs) } -> std::same_as<bool>;
};

// Crosses nothing: every exception frame ends the walk.
struct no_exception_frames {
  constexpr bool operator()(registers<arm>& /*regs*/) const noexcept { return false; }
};

} // namespace vtr::unwind::ehabi
