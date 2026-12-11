// Reset of the riscv32 virt image. QEMU (-bios none) starts hart 0 in machine mode at
// 0x80000000 with a0 = hart ID and a1 = the device tree, which this image does not read:
// the addresses below are fixed by QEMU's virt board (hw/riscv/virt.c memory map).
#include <cstddef>
#include <cstdint>
#include <vtr/platform/platform.hpp>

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
// but hart 0 park, before they touch a stack, .bss or the PMP (review RV-8).
asm(R"(
  .section .text.vtr_start,"ax",@progbits
  .globl _start
_start:
  csrw mie, zero
  csrci mstatus, 8
  csrr t0, mhartid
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

constexpr std::uintptr_t uart0 = 0x10000000;       // NS16550A, QEMU's -serial
constexpr std::uint32_t uart_clock_hz = 3'686'400; // its input clock (virt.c)
constexpr std::uintptr_t clint = 0x02000000;       // SiFive CLINT
constexpr std::uintptr_t clint_msip = clint;       // hart 0's MSIP
constexpr std::uintptr_t clint_mtimecmp = clint + 0x4000;
constexpr std::uintptr_t clint_mtime = clint + 0xbff8;
constexpr std::uint32_t timebase_hz = 10'000'000; // RISCV_ACLINT_DEFAULT_TIMEBASE_FREQ
constexpr std::uint32_t baud = 115200;
constexpr unsigned line_count = vtr::platform::soft_line_count;
} // namespace

void vtr::platform::route_device_lines(std::span<const std::uint16_t> sources) noexcept {
  rv::plic::setup({plic_base, plic_context, sources, soft_line_count});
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
  b.uart = uart0;
  b.uart_divisor = static_cast<std::uint16_t>(uart_clock_hz / (16 * baud));
  b.mtime = clint_mtime;
  b.mtimecmp = clint_mtimecmp;
  b.timer_hz = timebase_hz;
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
