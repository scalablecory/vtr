// QEMU's riscv32 `sifive_u` for src/startup.cpp: the addresses of its hw/riscv/sifive_u.c, and
// the hart that runs. Hart 0 is the FU540's management core, whose ISA QEMU fixes and which
// lacks what the images are compiled for: the first application hart runs, and hart 0 parks.
#pragma once

#include <cstdint>

#define VTR_RV_BOOT_HART 1

namespace board {
inline constexpr std::uintptr_t uart = 0; // no NS16550: src/semihosting_console.cpp
inline constexpr std::uint16_t uart_divisor = 0;
inline constexpr std::uintptr_t clint = 0x02000000;     // SiFive CLINT
inline constexpr std::uint32_t timebase_hz = 1'000'000; // CLINT_TIMEBASE_FREQ
// Hart 0 has a machine context alone, so hart 1's is the second.
inline constexpr unsigned plic_context = 1;
} // namespace board
