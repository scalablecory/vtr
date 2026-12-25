// How to go from an exception's entry to the code that it interrupted: the entry's unwind
// table (decision 0257 item 13). In an object of its own, which only a reference to
// `vtr_interrupted_frames` links, so an image that never asks has no such table. A backtrace
// (vtr::platform::print_trace, a crash's trace) then goes on into the interrupted code.
//
// The one place where the table is looked up is the entry's call (`vtr_a64_call`,
// vectors.cpp): the stack pointer there is at the saved registers, whose offsets that file
// gives. The registers that a function keeps for its caller need no word: the entry has not
// changed them. The "S" marks the caller as interrupted: its address is where it was, not a
// return address.
//
// Code interrupted inside a handler (SPSR's lowest bit: it ran on SP_EL1) gets the stack
// pointer 0: the entry may have moved SP_EL1 to report the fault, and does not keep it, so
// what led there cannot be found. A walk stops at such a frame.
//
// Written by hand, since `.cfi_startproc` describes only code of its own file.
// NOLINTBEGIN(hicpp-no-assembler)
asm(R"(
  .globl vtr_interrupted_frames
  .set vtr_interrupted_frames, 0
  .section .eh_frame,"a",@progbits
  .balign 8
1:
  .long 3f - 2f
2:
  .long 0                                       // a CIE
  .byte 1
  .asciz "zRS"
  .uleb128 4
  .sleb128 -8
  .byte 72                                      // the return address's column: a free one
  .uleb128 1
  .byte 0x1b                                    // addresses: relative, 4 bytes, signed
  .balign 8, 0
3:
  .long 5f - 4f
4:
  .long 4b - 1b                                 // its CIE
  .long vtr_a64_call - .
  .long 4                                       // the call's length
  .uleb128 0
  // The interrupted sp: [sp, 248], and with ([sp, 264] & 1) - 1, which is 0 in a handler.
  .byte 0x0f, 13, 0x8f, 0xf8, 0x01, 0x06, 0x8f, 0x88, 0x02, 0x06, 0x31, 0x1a, 0x31, 0x1c, 0x1a
  .byte 0x10, 30, 3, 0x8f, 0xf0, 0x01           // x30 at sp + 240
  .byte 0x10, 72, 3, 0x8f, 0x80, 0x02           // ELR at sp + 256
  .balign 8, 0
5:
  .text
)");
// NOLINTEND(hicpp-no-assembler)
