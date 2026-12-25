// The MPS2 AN505 platform (phase 8's constrained profile): the composition root for images
// on QEMU's `mps2-an505` (a Cortex-M33 in Secure state, no firmware). The image starts at
// its own vector table: the reset handler copies .data, clears .bss, runs the static
// constructors, sets up the machine (hal/cortex_m: the NVIC, two CMSDK timers, the CMSDK
// UART console, the main stack's limit) and calls the application's
// `vtr::platform::app_main`. No MMU, no networking: coroutine frames come from the default
// pool over the system pages, every byte of RAM between .bss and the main stack, and
// running out of them throws out_of_space where the coroutine is called.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/cortex_m/cortex_m.hpp>

namespace vtr::platform {

// --- the machine (hal/cortex_m) -------------------------------------------------------------
namespace cpu = cortex_m::cpu;
using cortex_m::console_try_again;
using cortex_m::enable_line;
using cortex_m::format;
using cortex_m::idle_source;
using cortex_m::interrupt_counts;
using cortex_m::interrupt_source;
using cortex_m::interrupts_taken;
using cortex_m::print;
using cortex_m::self_interrupt;
using cortex_m::serial_console;
using cortex_m::set_interrupt_sink;
using cortex_m::vformat;
using cortex_m::vprint;
using cortex_m::write;

// The main stack's size, at the top of RAM: link.ld reserves it (change both).
inline constexpr std::size_t main_stack_bytes = 16 * 1024;

// --- coroutine frames -----------------------------------------------------------------------
// The default pool (decision 0040) over the system pages: one region, every byte of RAM from
// the end of .bss to the bottom of the main stack (decision 0113 item 6; link.ld's symbols,
// installed at reset by src/runtime.cpp): a composition needing more than the region holds
// panics at the frame allocation that does not fit. The counters are the default pool's:
// blocks allocated, those too large for a bucket (sent to pages: "fallbacks"), in use, and
// the largest block taken, in bytes.
struct frame_counters {
  std::size_t allocations = 0, fallbacks = 0, in_use = 0, largest = 0;
};
frame_counters default_frames() noexcept;
// Bytes of the system pages' region: the RAM link.ld leaves free.
std::size_t frame_pool_bytes() noexcept;

// --- where the program is --------------------------------------------------------------------
// Prints the calls that lead here (platforms/x86_64-uefi's platform.hpp has the contract).
// After interrupted code it prints that the next lines can be wrong: on Arm the tables do not
// describe the stack in a function's first and last instructions.
void print_trace() noexcept;

// --- end of run -----------------------------------------------------------------------------
// Exits QEMU through semihosting with status 33 for 0 and 35 otherwise (the statuses the
// UEFI platforms give).
[[noreturn]] void finish(int status) noexcept;
int app_main() noexcept;

// --- the arch-neutral names (decision 0036), those this profile has ------------------------
using clock = cortex_m::timer_clock;
using interrupt_lines = cortex_m::nvic_lines;
inline void disable_interrupts() noexcept { cpu::irq_disable(); }

} // namespace vtr::platform
