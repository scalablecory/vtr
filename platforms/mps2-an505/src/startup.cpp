// Reset and the vector table of the MPS2 AN505 image (QEMU's mps2-an505: the Cortex-M33
// starts in Secure state at the table QEMU finds at 0x10000000, the Secure alias of the
// code SRAM). Addresses and interrupt numbers: the AN505 application note (Arm DAI 0505)
// and the SSE-200 subsystem's (Arm 101104).
#include <cstddef>
#include <cstdint>
#include <vtr/platform/platform.hpp>

extern "C" {
// From link.ld.
extern std::uint32_t __data_load[], __data_start[], __data_end[], __bss_start[], __bss_end[];
extern std::uint32_t __stack_bottom[], __stack_top[];
extern void (*__init_array_start[])();
extern void (*__init_array_end[])();
}

namespace vtr::platform::detail {
void setup_pages() noexcept; // runtime.cpp: the system pages, before any allocation
}

namespace {
namespace cm = vtr::cortex_m;

// Secure aliases (address bit 28): the peripheral protection controllers leave every
// peripheral Secure-only after reset.
constexpr std::uintptr_t uart0 = 0x50200000;    // FPGA UART 0 (QEMU's -serial)
constexpr std::uintptr_t timer0 = 0x50000000;   // SSE-200 CMSDK timer 0, interrupt 3
constexpr std::uintptr_t timer1 = 0x50001000;   // SSE-200 CMSDK timer 1, interrupt 4
constexpr std::uint32_t sysclk_hz = 20'000'000; // QEMU's AN505 system and peripheral clock
constexpr std::uint32_t baud = 115200;
constexpr unsigned external_irqs = 96; // the AN505's NVIC: 32 SSE-200 + 64 expansion
// Interrupt lines for the run loop's sink: line 0 is the SSE-200's dual timer (interrupt 5),
// the others its message units and security controllers, which raise nothing until a program
// sets them up, so software may raise theirs.
constexpr unsigned line_base = 5, line_count = 8;

[[noreturn]] void reset() noexcept;
} // namespace

using vtr_handler = void (*)() noexcept;
// Exceptions 1 to 15, then the external interrupts. The first word is the initial main
// stack pointer.
struct vtr_vector_table {
  std::uint32_t* stack;
  vtr_handler core[15];
  vtr_handler external[external_irqs];
};

namespace {
constexpr vtr_vector_table make_table() noexcept {
  vtr_vector_table t{};
  t.stack = __stack_top;
  t.core[0] = &reset;                    // 1 reset
  t.core[1] = &cm::vtr_cm_route_system;  // 2 NMI
  for (unsigned e = 3; e <= 7; ++e)      // HardFault, MemManage, BusFault, UsageFault,
    t.core[e - 1] = &cm::vtr_cm_fault;   // SecureFault
  t.core[10] = &cm::vtr_cm_route_system; // 11 SVCall
  t.core[11] = &cm::vtr_cm_route_system; // 12 DebugMonitor
  t.core[13] = &cm::vtr_cm_route_system; // 14 PendSV
  t.core[14] = &cm::vtr_cm_route_system; // 15 SysTick
  for (auto& h : t.external)
    h = &cm::vtr_cm_route_irq;
  return t;
}
} // namespace

extern "C" [[gnu::section(".vectors"), gnu::used]] constinit const vtr_vector_table vtr_vectors =
    make_table();

namespace {
[[noreturn]] void reset() noexcept {
  vtr::platform::cpu::irq_disable();
  // .data from its load address in the code memory, .bss cleared. The compiler may turn
  // these loops into memcpy and memset calls; that is safe because both are ordinary code
  // in .text that use no data, not because the loops avoid them.
  for (std::uint32_t *s = __data_load, *d = __data_start; d < __data_end;)
    *d++ = *s++;
  for (std::uint32_t* d = __bss_start; d < __bss_end;)
    *d++ = 0;
  vtr::platform::detail::setup_pages();
  cm::board b;
  b.uart = uart0;
  b.uart_divider = sysclk_hz / baud;
  b.time_base = timer1;
  b.time_base_irq = 4;
  b.deadline = timer0;
  b.deadline_irq = 3;
  b.timer_hz = sysclk_hz;
  b.line_irq_base = line_base;
  b.line_count = line_count;
  b.stack_limit = reinterpret_cast<std::uintptr_t>(__stack_bottom);
  // The first pass through zero a quarter second in, inside every run: a run then crosses
  // a wrap of the 32-bit counter, which otherwise comes every 214 s (M3 review M3A-7).
  b.time_base_first = sysclk_hz / 4;
  cm::setup(b);
  // Static constructors run after setup, so one that panics is reported.
  for (auto* f = __init_array_start; f < __init_array_end; ++f)
    (*f)();
  vtr::platform::cpu::irq_enable();
  vtr::platform::finish(vtr::platform::app_main());
}
} // namespace
