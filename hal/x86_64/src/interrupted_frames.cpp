// How to go from an interrupt's entry stub to the code that it interrupted: the stub's unwind
// table (decision 0257 item 13). In an object of its own, which only a reference to
// `vtr_interrupted_frames` links, so an image that never asks has no such table. A backtrace
// (vtr::platform::print_trace, a crash's trace) then goes on into the interrupted code.
//
// The one place where the table is looked up is the stub's call (`vtr_isr_call`, isr.cpp):
// the stack pointer there is at `detail::interrupt_frame`, which has the interrupted rsp and
// rip where this says. The registers that a function keeps for its caller need no word: the
// stub has not changed them. The "S" marks the caller as interrupted: its address is where
// it was, not a return address.
//
// Written by hand, since `.cfi_startproc` describes only code of its own file.
// NOLINTBEGIN(hicpp-no-assembler)
asm(R"(
  .globl vtr_interrupted_frames
  .set vtr_interrupted_frames, 0
  .section .eh_frame,"a",@unwind
  .balign 8
1:
  .long 3f - 2f
2:
  .long 0                                       # a CIE
  .byte 1
  .asciz "zRS"
  .uleb128 1
  .sleb128 -8
  .byte 16                                      # the return address's column: rip
  .uleb128 1
  .byte 0x1b                                    # addresses: relative, 4 bytes, signed
  .balign 8, 0
3:
  .long 5f - 4f
4:
  .long 4b - 1b                                 # its CIE
  .long vtr_isr_call - .
  .long 5                                       # the call's length
  .uleb128 0
  .byte 0x0f, 4, 0x77, 0xa0, 0x01, 0x06         # the interrupted rsp: at rsp + 160
  .byte 0x10, 16, 3, 0x77, 0x88, 1              # rip at rsp + 136
  .balign 8, 0
5:
  .text
)");
// NOLINTEND(hicpp-no-assembler)
