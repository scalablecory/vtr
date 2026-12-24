// Reset of the riscv32 image. QEMU (-bios none) starts every hart in machine mode at
// 0x80000000 with a0 = hart ID and a1 = the device tree, which this image does not read: the
// board's header has the addresses. The board is QEMU's `virt`, or its `sifive_u` where the
// build defines VTR_RV_BOARD_SIFIVE_U.
#if defined(VTR_RV_BOARD_SIFIVE_U)
#include "board_sifive_u.hpp"
#else
#include "board_virt.hpp"
#endif

#include <cstddef>
#include <cstdint>
#include <vtr/platform/platform.hpp>

#define VTR_RV_TEXT_OF(x) #x
#define VTR_RV_TEXT(x) VTR_RV_TEXT_OF(x)

extern "C" {
// From link.ld.
extern std::uint32_t __data_load[], __data_start[], __data_end[], __bss_start[], __bss_end[];
extern std::uint32_t __stack_guard[], __stack_bottom[];
extern void (*__init_array_start[])();
extern void (*__init_array_end[])();
[[noreturn]] void vtr_rv_reset() noexcept;
}

// The first instructions: the trap vector and its stack before anything can trap, then
// the main stack and C++. gp is not set: the image is linked without a __global_pointer$,
// so the linker does not relax accesses to it. Every hart starts here (-bios none); all
// but VTR_RV_BOOT_HART park, before they touch a stack, .bss or the PMP (review RV-8), in
// instructions that every hart has.
asm(".set .Lboot_hart, " VTR_RV_TEXT(VTR_RV_BOOT_HART) R"(
  .section .text.vtr_start,"ax",@progbits
  .globl _start
_start:
  csrw mie, zero
  csrci mstatus, 8
  csrr t0, mhartid
  .if .Lboot_hart
  addi t0, t0, -.Lboot_hart
  .endif
  bnez t0, 1f
  la t0, vtr_rv_trap_stack_top
  csrw mscratch, t0
  la t0, vtr_rv_trap_entry
  csrw mtvec, t0
  la sp, __stack_top
  tail vtr_rv_reset
1:
  wfi
  j 1b
)");

namespace vtr::platform::detail {
void setup_pages() noexcept; // runtime.cpp: the system pages, before any allocation
}

namespace {
namespace rv = vtr::riscv;

// The CLINT's registers of the hart that runs.
constexpr std::uintptr_t clint_msip = board::clint + 4 * VTR_RV_BOOT_HART;
constexpr std::uintptr_t clint_mtimecmp = board::clint + 0x4000 + 8 * VTR_RV_BOOT_HART;
constexpr std::uintptr_t clint_mtime = board::clint + 0xbff8;
constexpr unsigned line_count = vtr::platform::soft_line_count;
} // namespace

void vtr::platform::route_device_lines(rv::plic::interrupt_source& sink,
                                       std::span<const std::uint16_t> sources) noexcept {
  rv::plic::setup(sink, {plic_base, board::plic_context, sources, soft_line_count});
}

extern "C" [[noreturn]] void vtr_rv_reset() noexcept {
  // .data from its load address, .bss cleared. The compiler may turn these loops into
  // memcpy and memset calls; that is safe because both are ordinary code that uses no data.
  for (std::uint32_t *s = __data_load, *d = __data_start; d < __data_end;)
    *d++ = *s++;
  for (std::uint32_t* d = __bss_start; d < __bss_end;)
    *d++ = 0;
  vtr::platform::detail::setup_pages();
  rv::board b;
  b.uart = board::uart;
  b.uart_divisor = board::uart_divisor;
  b.mtime = clint_mtime;
  b.mtimecmp = clint_mtimecmp;
  b.timer_hz = board::timebase_hz;
  b.msip = clint_msip;
  b.line_count = line_count;
  b.stack_guard = reinterpret_cast<std::uintptr_t>(__stack_guard);
  b.stack_guard_bytes =
      static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(__stack_bottom) -
                                 reinterpret_cast<std::uintptr_t>(__stack_guard));
  rv::setup(b);
  // Static constructors run after setup, so one that panics is reported.
  for (auto* f = __init_array_start; f < __init_array_end; ++f)
    (*f)();
  vtr::platform::cpu::irq_enable();
  vtr::platform::finish(vtr::platform::app_main());
}
