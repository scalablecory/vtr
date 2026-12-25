// The riscv32 virt platform (the constrained profile on RV32, decision 0041): the
// composition root for images on QEMU's riscv32 `virt` with no firmware, its hart
// configured with the RP2350 Hazard3 cores' ISA. Reset (`_start`) installs the trap vector
// and its stack, copies .data, clears .bss, runs the static constructors, sets up the
// machine (hal/riscv: the CLINT's machine timer and software interrupt, the NS16550
// console, the stack guard) and calls the application's `vtr::platform::app_main`. No
// MMU, no networking: coroutine frames come from the default pool over the system pages,
// every byte of RAM between .bss and the main stack's guard, and running out of them throws
// out_of_space where the coroutine is called.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/riscv/plic.hpp>
#include <vtr/riscv/riscv.hpp>

namespace vtr::platform {

// --- the machine (hal/riscv) ----------------------------------------------------------------
namespace cpu = riscv::cpu;
using riscv::console_try_again;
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

// The main stack's size, at the top of RAM: link.ld reserves it (change both).
inline constexpr std::size_t main_stack_bytes = 16 * 1024;

// --- device interrupts (the PLIC, hal/riscv plic.hpp) ---------------------------------------
// QEMU virt's PLIC (hart 0's machine context is context 0) and the devices on it this
// platform names: the goldfish RTC, whose alarm is the device line the tests use.
inline constexpr std::uintptr_t plic_base = 0x0c000000;
inline constexpr unsigned plic_context = 0;
inline constexpr std::uintptr_t rtc_base = 0x00101000;
inline constexpr std::uint16_t rtc_source = 11;
inline constexpr std::uint16_t uart_source = 10;
// The software lines (self_interrupt), 0 to soft_line_count - 1; device lines follow.
inline constexpr unsigned soft_line_count = 8;
// Routes PLIC `sources` to `sink`'s lines soft_line_count + i (riscv::plic::setup).
void route_device_lines(riscv::plic::interrupt_source& sink,
                        std::span<const std::uint16_t> sources) noexcept;
using riscv::plic::enable_line;

// --- coroutine frames -----------------------------------------------------------------------
// The default pool (decision 0040) over the system pages: one region, every byte of RAM from
// the end of .bss to the main stack's guard (decision 0113 item 6; link.ld's symbols,
// installed at reset by src/runtime.cpp). The counters are the default pool's: blocks
// allocated, those too large for a bucket ("fallbacks"), in use, and the largest block
// taken, in bytes.
struct frame_counters {
  std::size_t allocations = 0, fallbacks = 0, in_use = 0, largest = 0;
};
frame_counters default_frames() noexcept;
// Bytes of the system pages' region: the RAM link.ld leaves free.
std::size_t frame_pool_bytes() noexcept;

// --- where the program is --------------------------------------------------------------------
// Prints the calls that lead here (platforms/x86_64-uefi's platform.hpp has the contract). It
// goes on into interrupted code from an interrupt hook (vtr/riscv/interrupt_hook.hpp); from
// any other handler it ends at the trap's entry.
void print_trace() noexcept;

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
