// A program for a Raspberry Pi Pico 2, without an operating system or an SDK (decision 0276).
// The program defines vtr::platform::app_main, and makes a pico2::computer of all that it uses
// (vtr/pico2/computer.hpp):
//
//   static pico::computer computer(pico::led);
//   int vtr::platform::app_main() noexcept {
//     auto [lamp] = computer.start();
//     computer.run(blink(computer.time(), lamp));
//     return 0;
//   }
//
// It runs on one Cortex-M33 core of the chip, from the board's flash. Memory: 520 KB in the chip,
// of which this uses 512, for the static objects, 16 KB of stack at the end, and all between
// them for what is allocated: tasks, and exceptions that are kept. When that is full, the call
// of a task throws out_of_space.
#pragma once

#include <cstddef>

namespace vtr::platform {

// The program. It is called with interrupts masked, and leaves them so. When it returns 0 the
// board sleeps for ever, or until a watchdog that runs starts it anew; anything else is a panic.
// An exception that leaves it is one too: `noexcept`, so that the text of what was thrown is
// printed. After each of them every pin has the level of the list (vtr/pico2/rest.hpp).
int app_main() noexcept;

// Writes text as printf does (vtr/core/printf.hpp has the conversions) to the part of the
// computer that takes it. Dropped without one, and before start().
[[gnu::format(printf, 1, 2)]] void print(const char* format, ...) noexcept;
void write(const char* text, std::size_t size) noexcept;

// Prints the addresses of the calls that lead here.
void print_trace() noexcept;

// The end of the program, as a return from app_main.
[[noreturn]] void finish(int status) noexcept;

// The size of the stack: link.ld reserves it (change both).
inline constexpr std::size_t main_stack_bytes = 16 * 1024;

// The bytes for what is allocated: all that the image's own objects and the stack leave.
std::size_t frame_pool_bytes() noexcept;

} // namespace vtr::platform
