// How to go from an interrupt hook to the code that was interrupted: the unwind tables of the
// trap entry and of the switch to the interrupted stack (decision 0257 item 13). In an object
// of its own, which only a reference to `vtr_interrupted_frames` links, so an image that
// never asks has no such table. A backtrace (vtr::platform::print_trace) then goes on into
// the interrupted code.
//
// Each table is looked up at one place, a call in machine.cpp:
// - `vtr_rv_switch_call`: s0 is the frame on the trap stack, which keeps the interrupted sp
//   and pc. They go on in t0 and t1, and a number that says so in t2: no code between the
//   two places saves those registers, so the walk carries what this table says.
// - `vtr_rv_trap_call`: sp is at the saved registers. The interrupted sp and pc are what
//   t0 and t1 hold, if t2 has the number. If it has not, the walk did not come through the
//   switch (it began in a handler on the trap stack); the pc is 0 then, the end of a walk.
//
// Written by hand, since `.cfi_startproc` describes only code of its own file.
// NOLINTBEGIN(hicpp-no-assembler)
asm(R"(
  .globl vtr_interrupted_frames
  .set vtr_interrupted_frames, 0
  .section .eh_frame,"a",@progbits
  .balign 4
1:
  .long 3f - 2f
2:
  .long 0                                       # a CIE for the switch
  .byte 1
  .asciz "zR"
  .uleb128 1
  .sleb128 -4
  .byte 1                                       # the return address's column: ra
  .uleb128 1
  .byte 0x1b                                    # addresses: relative, 4 bytes, signed
  .balign 4, 0
3:
  .long 5f - 4f
4:
  .long 4b - 1b                                 # its CIE
  .long vtr_rv_switch_call - .
  .long 4                                       # at least the call's length
  .uleb128 0
  .byte 0x0c, 8, 16                             # the frame's end: s0 + 16
  .byte 0x81, 1                                 # ra at -4
  .byte 0x88, 2                                 # s0 at -8
  .byte 0x85, 3                                 # t0: the interrupted sp, at -12
  .byte 0x86, 4                                 # t1: the interrupted pc, at -16
  .byte 0x16, 7, 5, 0x0c, 0x57, 0x52, 0x4b, 0x7e # t2: the number
  .balign 4, 0
5:
6:
  .long 8f - 7f
7:
  .long 0                                       # a CIE for the trap entry
  .byte 1
  .asciz "zRS"
  .uleb128 1
  .sleb128 -4
  .byte 0                                       # the return address's column: x0's, free
  .uleb128 1
  .byte 0x1b
  .balign 4, 0
8:
  .long 10f - 9f
9:
  .long 9b - 6b                                 # its CIE
  .long vtr_rv_trap_call - .
  .long 8                                       # at least the call's length
  .uleb128 0
  .byte 0x0c, 5, 0                              # the interrupted sp: t0
  .byte 0x10, 1, 2, 0x72, 0                     # ra at sp + 0
  # The interrupted pc: t1 * (t2 == the number).
  .byte 0x16, 0, 11, 0x77, 0, 0x0c, 0x57, 0x52, 0x4b, 0x7e, 0x29, 0x76, 0, 0x1e
  .balign 4, 0
10:
  .text
)");
// NOLINTEND(hicpp-no-assembler)
