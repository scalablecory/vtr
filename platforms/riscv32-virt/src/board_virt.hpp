// QEMU's riscv32 `virt` for src/startup.cpp: the addresses of its hw/riscv/virt.c, and the
// hart that runs.
#pragma once

#include <cstdint>
#include <vtr/platform/platform.hpp>

#define VTR_RV_BOOT_HART 0

namespace board {
inline constexpr std::uintptr_t uart = 0x10000000;        // NS16550A, QEMU's -serial
inline constexpr std::uint32_t uart_clock_hz = 3'686'400; // its input clock
inline constexpr std::uint32_t baud = 115200;
inline constexpr std::uint16_t uart_divisor = uart_clock_hz / (16 * baud);
inline constexpr std::uintptr_t clint = 0x02000000;      // SiFive CLINT
inline constexpr std::uint32_t timebase_hz = 10'000'000; // RISCV_ACLINT_DEFAULT_TIMEBASE_FREQ
inline constexpr unsigned plic_context = vtr::platform::plic_context;
} // namespace board
