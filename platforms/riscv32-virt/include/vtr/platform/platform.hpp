// The riscv32 virt platform (the constrained profile on RV32, decision 0041): the
// composition root for images on QEMU's riscv32 `virt` with no firmware, its hart
// configured with the RP2350 Hazard3 cores' ISA. Reset (`_start`) installs the trap vector
// and its stack, copies .data, clears .bss, runs the static constructors, sets up the
// machine (hal/riscv: the CLINT's machine timer and software interrupt, the NS16550
// console, the stack guard) and calls the application's `vtr::platform::app_main`. No
// heap, no MMU, no networking: coroutine frames come from the default pool over a fixed
// page region, and running out of it panics.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/riscv/riscv.hpp>

namespace vtr::platform {

// --- the machine (hal/riscv) ----------------------------------------------------------------
namespace cpu = riscv::cpu;
using riscv::format;
using riscv::idle_source;
using riscv::interrupt_counts;
using riscv::interrupts_taken;
using riscv::print;
using riscv::self_interrupt;
using riscv::serial_console;
using riscv::set_interrupt_sink;
using riscv::timer_hz;
using riscv::vformat;
using riscv::vprint;
using riscv::write;

inline constexpr std::size_t main_stack_bytes = 16 * 1024;

// --- coroutine frames -----------------------------------------------------------------------
// The default pool (decision 0040) over a fixed region of system pages (src/runtime.cpp,
// installed at reset). The counters are the default pool's: blocks allocated, those too
// large for a bucket ("fallbacks"), in use, and the largest block taken, in bytes.
struct frame_counters {
  std::size_t allocations = 0, fallbacks = 0, in_use = 0, largest = 0;
};
frame_counters default_frames() noexcept;
std::size_t frame_pool_bytes() noexcept;

// --- end of run -----------------------------------------------------------------------------
// Exits QEMU through semihosting with status 33 for 0 and 35 otherwise (the statuses every
// platform gives).
[[noreturn]] void finish(int status) noexcept;
int app_main() noexcept;

// --- the arch-neutral names (decision 0036), those this profile has ------------------------
using clock = riscv::timer_clock;
using interrupt_lines = riscv::soft_lines;
inline void disable_interrupts() noexcept { cpu::irq_disable(); }

} // namespace vtr::platform
