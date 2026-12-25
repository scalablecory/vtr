// Exception entry (Arm ARM D1.10). The image runs at EL1 on SP_EL0 (the main stack) and
// takes exceptions on SP_EL1 (a stack of its own), so the "current EL with SP0" vectors
// are the ordinary ones, and an overflow of the main stack into its guard page is taken
// on a good stack and diagnosed. An exception while on SP_EL1 (inside a handler) uses
// the "current EL with SPx" vectors and is fatal.
//
// Every entry saves x0-x30, SP_EL0, ELR, SPSR, ESR and FAR, and q0-q31 with FPCR and
// FPSR: the handlers are ordinary C++ the compiler may vectorize. 816 bytes a frame.
#include "core_setup.hpp"
#include <cstddef>
#include <cstdint>
#include <vtr/aarch64/aarch64.hpp>

namespace vtr::aarch64::detail {
extern "C" void vtr_a64_exception(exception_frame* f, std::uint64_t kind) noexcept;
}

// Frame: x0..x30 at 0..240, sp_el0 248, elr 256, spsr 264, esr 272, far 280, then
// fpcr/fpsr at 288/296 and q0..q31 at 304..816.
asm(R"(
  .text
  .balign 2048
  .globl vtr_a64_vectors
vtr_a64_vectors:
  .irp kind, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
  .balign 128
  .if \kind >= 4 && \kind < 8
  // On SP_EL1 (inside a handler: fatal): the first such entry restarts SP_EL1 at the
  // exception stack's top (core_block::fatal_top, then cleared), so an exhausted stack
  // does not fault again on this frame forever. TPIDRRO_EL0 (no EL0 here) holds x0.
  msr tpidrro_el0, x0
  mrs x0, tpidr_el1
  cbz x0, 1f
  ldr x0, [x0, #80]
  cbz x0, 1f
  mov sp, x0
  mrs x0, tpidr_el1
  str xzr, [x0, #80]
1:
  mrs x0, tpidrro_el0
  .endif
  sub sp, sp, #816
  stp x0, x1, [sp, #0]
  mov x1, #\kind
  b vtr_a64_entry
  .endr

vtr_a64_entry:
  stp x2, x3, [sp, #16]
  stp x4, x5, [sp, #32]
  stp x6, x7, [sp, #48]
  stp x8, x9, [sp, #64]
  stp x10, x11, [sp, #80]
  stp x12, x13, [sp, #96]
  stp x14, x15, [sp, #112]
  stp x16, x17, [sp, #128]
  stp x18, x19, [sp, #144]
  stp x20, x21, [sp, #160]
  stp x22, x23, [sp, #176]
  stp x24, x25, [sp, #192]
  stp x26, x27, [sp, #208]
  stp x28, x29, [sp, #224]
  mrs x2, sp_el0
  stp x30, x2, [sp, #240]
  mrs x2, elr_el1
  mrs x3, spsr_el1
  stp x2, x3, [sp, #256]
  mrs x2, esr_el1
  mrs x3, far_el1
  stp x2, x3, [sp, #272]
  mrs x2, fpcr
  mrs x3, fpsr
  stp x2, x3, [sp, #288]
  msr fpcr, xzr               // handlers run in the default mode (round to nearest, no
  msr fpsr, xzr               // flush to zero) whatever the interrupted code had set
  add x2, sp, #304
  stp q0, q1, [x2, #0]
  stp q2, q3, [x2, #32]
  stp q4, q5, [x2, #64]
  stp q6, q7, [x2, #96]
  stp q8, q9, [x2, #128]
  stp q10, q11, [x2, #160]
  stp q12, q13, [x2, #192]
  stp q14, q15, [x2, #224]
  stp q16, q17, [x2, #256]
  stp q18, q19, [x2, #288]
  stp q20, q21, [x2, #320]
  stp q22, q23, [x2, #352]
  stp q24, q25, [x2, #384]
  stp q26, q27, [x2, #416]
  stp q28, q29, [x2, #448]
  stp q30, q31, [x2, #480]
  mov x0, sp
  .globl vtr_a64_call
vtr_a64_call:                 // interrupted_frames.cpp describes the stack at this call
  bl vtr_a64_route
  add x2, sp, #304
  ldp q0, q1, [x2, #0]
  ldp q2, q3, [x2, #32]
  ldp q4, q5, [x2, #64]
  ldp q6, q7, [x2, #96]
  ldp q8, q9, [x2, #128]
  ldp q10, q11, [x2, #160]
  ldp q12, q13, [x2, #192]
  ldp q14, q15, [x2, #224]
  ldp q16, q17, [x2, #256]
  ldp q18, q19, [x2, #288]
  ldp q20, q21, [x2, #320]
  ldp q22, q23, [x2, #352]
  ldp q24, q25, [x2, #384]
  ldp q26, q27, [x2, #416]
  ldp q28, q29, [x2, #448]
  ldp q30, q31, [x2, #480]
  ldp x2, x3, [sp, #288]
  msr fpcr, x2
  msr fpsr, x3
  ldp x2, x3, [sp, #256]
  msr elr_el1, x2
  msr spsr_el1, x3
  ldp x30, x2, [sp, #240]
  msr sp_el0, x2
  ldp x28, x29, [sp, #224]
  ldp x26, x27, [sp, #208]
  ldp x24, x25, [sp, #192]
  ldp x22, x23, [sp, #176]
  ldp x20, x21, [sp, #160]
  ldp x18, x19, [sp, #144]
  ldp x16, x17, [sp, #128]
  ldp x14, x15, [sp, #112]
  ldp x12, x13, [sp, #96]
  ldp x10, x11, [sp, #80]
  ldp x8, x9, [sp, #64]
  ldp x6, x7, [sp, #48]
  ldp x4, x5, [sp, #32]
  ldp x2, x3, [sp, #16]
  ldp x0, x1, [sp, #0]
  add sp, sp, #816
  eret
)");

static_assert(sizeof(vtr::aarch64::exception_frame) == 288);
static_assert(offsetof(vtr::aarch64::detail::core_block, fatal_top) ==
              vtr::aarch64::detail::core_block_fatal_top); // the vectors' #80
