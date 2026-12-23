// An image's own console, for a board without an NS16550: VTR_RISCV_CONSOLE(function), written
// once at namespace scope in one of the image's files, makes `function` (a `void(char)
// noexcept`) take every character that write() and print() put out, a newline as '\n'. The
// board's `uart` is then left 0.
//
// It is called wherever the HAL prints: from the trap handler when an exception is reported,
// on the trap stack with interrupts masked, and before the static constructors have run. So
// it must not wait without a bound, and it uses no state that a constructor sets up.
//
// Pay for use: the HAL calls `vtr_rv_console_put`, a weak alias of its NS16550's function,
// which the macro defines instead. An image without the macro has the same code as with a
// direct call. One console per image: a second definition is a link error.
#pragma once

// Defines the image's console (the header comment).
#define VTR_RISCV_CONSOLE(function)                                                                \
  extern "C" void vtr_rv_console_put(char c) noexcept {                                            \
    static_assert(noexcept((function)(c)), "a console is noexcept");                               \
    (function)(c);                                                                                 \
  }
