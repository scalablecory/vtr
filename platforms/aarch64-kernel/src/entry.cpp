// Kernel-image entry on AArch64 (decision 0050): the arm64 Image header, the exception
// level normalized to EL1, the image relocated to where it was loaded, the device tree,
// the machine, the memory, then the application. The device rules are board.cpp's, the
// CPU's hal/aarch64's, the tree reading devicetree's and board.hpp's.
#include "board_detail.hpp"
#include <vtr/allocators/pages.hpp>

extern "C" {
using init_fn = void (*)();
extern init_fn __init_array_start[];
extern init_fn __init_array_end[];
extern char __image_start[], __text_start[], __rodata_start[], __data_start[], __image_end[];
[[noreturn]] void vtr_kernel_main(std::uint64_t dtb, std::uint64_t entry_el) noexcept;
}

// The header (Linux Documentation/arch/arm64/booting.rst): a branch, text_offset 0x80000
// (where the Pi firmware and QEMU put kernel8.img), the image size (bss included, so the
// loader puts nothing there), flags 0xa (little-endian, 4 KiB pages, anywhere in RAM),
// the magic "ARM\x64".
//
// The firmware enters with x0 the tree's address, the MMU and data cache off, at EL2 (the
// Pi firmware, QEMU's raspi machines) or EL1 (QEMU's virt and xlnx-zcu102 by default).
// CurrentEL is read: from EL2, EL1 is made AArch64, given the counters and timers, FP and
// SIMD untrapped, the real MIDR and MPIDR, and entered with every exception masked. EL3
// is not handled (a firmware that enters there is not one this platform runs under): the
// core parks. A core other than Aff0 = 0 parks too (the firmware holds the others; one
// that arrives here is a firmware this platform does not know).
//
// Then, still without a stack: the relocations (R_AARCH64_RELATIVE only: a static PIE
// linked at 0) are applied at the load address, the bss is cleared, and the boot stack
// is taken. Every access before the MMU is on is an aligned word (device memory faults
// on anything else).
asm(R"(
  .section .text.header, "ax"
  .globl vtr_kernel_header
vtr_kernel_header:
  b vtr_kernel_start
  .long 0
  .quad 0x80000
  .quad __image_size
  .quad 0xa
  .quad 0, 0, 0
  .ascii "ARM\x64"
  .long 0

  .text
  .balign 8
vtr_kernel_start:
  mov x19, x0
  mrs x20, CurrentEL
  lsr x20, x20, #2
  and x20, x20, #3
  mrs x1, mpidr_el1
  tst x1, #0xff
  b.ne vtr_kernel_park
  cmp x20, #3
  b.eq vtr_kernel_park
  cmp x20, #2
  b.ne 1f
  mov x1, #(1 << 31)          // HCR_EL2.RW: EL1 runs AArch64; nothing trapped to EL2
  msr hcr_el2, x1
  mrs x1, cnthctl_el2
  orr x1, x1, #3              // EL1PCTEN, EL1PCEN: EL1 reads the counter, uses the timer
  msr cnthctl_el2, x1
  msr cntvoff_el2, xzr        // the virtual count is the physical one
  mov x1, #0x33ff             // CPTR_EL2: RES1 bits only (TFP clear: FP and SIMD not trapped)
  msr cptr_el2, x1
  msr hstr_el2, xzr
  mrs x1, midr_el1
  msr vpidr_el2, x1
  mrs x1, mpidr_el1
  msr vmpidr_el2, x1
  movz x1, #0x0800            // SCTLR_EL1: RES1 bits, MMU and caches off
  movk x1, #0x30d0, lsl #16
  msr sctlr_el1, x1
  mov x1, #0x3c5              // SPSR_EL2: EL1h, D, A, I, F masked
  msr spsr_el2, x1
  adr x1, 1f
  msr elr_el2, x1
  eret
1:
  msr daifset, #0xf
  mov x1, #(3 << 20)          // CPACR_EL1.FPEN: compiled code uses FP and SIMD registers
  msr cpacr_el1, x1
  movz x1, #0x0800
  movk x1, #0x30d0, lsl #16
  msr sctlr_el1, x1           // MMU, caches and alignment checks off until setup
  isb
  adrp x2, __image_start      // the load address (the image is linked at 0)
  add x2, x2, :lo12:__image_start
  adrp x3, __rela_start
  add x3, x3, :lo12:__rela_start
  adrp x4, __rela_end
  add x4, x4, :lo12:__rela_end
2:
  cmp x3, x4
  b.hs 3f
  ldp x5, x6, [x3], #16       // r_offset, r_info
  ldr x7, [x3], #8            // r_addend
  cmp w6, #1027               // R_AARCH64_RELATIVE
  b.ne vtr_kernel_park
  add x7, x7, x2
  str x7, [x2, x5]
  b 2b
3:
  adrp x3, __bss_start
  add x3, x3, :lo12:__bss_start
  adrp x4, __bss_end
  add x4, x4, :lo12:__bss_end
4:
  cmp x3, x4
  b.hs 5f
  stp xzr, xzr, [x3], #16
  b 4b
5:
  adrp x1, vtr_kernel_boot_stack_top
  add x1, x1, :lo12:vtr_kernel_boot_stack_top
  mov sp, x1
  mov x29, #0
  mov x30, #0
  mov x0, x19
  mov x1, x20
  b vtr_kernel_main

  .globl vtr_kernel_park
vtr_kernel_park:
  wfe
  b vtr_kernel_park

  .bss
  .balign 16
vtr_kernel_boot_stack:
  .space 16384
vtr_kernel_boot_stack_top:
  .text
)");

namespace vtr::platform::detail {
namespace {
boot_info boot{};
constinit memory_provider provider;
constinit std::optional<devicetree::blob> parsed_tree; // set once, before anything reads it

std::uint64_t page_up(std::uint64_t a) noexcept { return (a + 4095) & ~std::uint64_t{4095}; }
std::uint64_t page_down(std::uint64_t a) noexcept { return a & ~std::uint64_t{4095}; }

// RAM below this is never mapped or handed out: address 0 faults, and the spin tables and
// the firmware's stubs live there.
constexpr std::uint64_t low_reserve = 64 * 1024;

// [a, b) of RAM less the image and the tree, added to the provider.
void add_free(std::uint64_t a, std::uint64_t b) noexcept {
  struct hole {
    std::uint64_t a, b;
  };
  const hole holes[] = {{page_down(boot.image_start), page_up(boot.image_end)},
                        {page_down(boot.dtb), page_up(boot.dtb + boot.dtb_size)}};
  // Cut the holes out in address order (two at most).
  const bool swap = holes[1].a < holes[0].a;
  const hole h0 = holes[swap ? 1 : 0], h1 = holes[swap ? 0 : 1];
  std::uint64_t at = a;
  for (const hole& h : {h0, h1}) {
    if (h.b <= at || h.a >= b)
      continue;
    if (h.a > at)
      (void)provider.add({reinterpret_cast<std::byte*>(at), h.a - at});
    at = h.b > at ? h.b : at;
  }
  if (at < b)
    (void)provider.add({reinterpret_cast<std::byte*>(at), b - at});
}

void setup_memory() noexcept {
  const auto& d = boot.board;
  for (unsigned i = 0; i < d.memory_count; ++i) {
    std::uint64_t a = page_up(d.memory[i].base), b = page_down(d.memory[i].base + d.memory[i].size);
    if (a < low_reserve)
      a = low_reserve;
    if (b > aarch64::max_mapped_ram)
      b = aarch64::max_mapped_ram;
    if (a < b)
      add_free(a, b);
  }
  boot.memory_bytes = provider.capacity();
  auto h = provider.allocate(heap_bytes, 4096);
  if (!h)
    panic("not enough memory for the heap (heap_bytes)");
  alloc::install_system_pages(*h); // decision 0040: frames and the allocator family
}

void map_memory() noexcept {
  const auto& d = boot.board;
  for (unsigned i = 0; i < d.memory_count; ++i) {
    std::uint64_t a = page_up(d.memory[i].base), b = page_down(d.memory[i].base + d.memory[i].size);
    if (a < low_reserve)
      a = low_reserve;
    if (b > aarch64::max_mapped_ram)
      b = aarch64::max_mapped_ram;
    if (a < b && !aarch64::map_ram(a, (b - a) / 4096))
      panic("RAM beyond the page tables");
  }
}

std::uint64_t us(std::uint64_t ticks) noexcept { return aarch64::counter_to_ns(ticks) / 1000; }
} // namespace

boot_info& boot_state() noexcept { return boot; }
} // namespace vtr::platform::detail

namespace vtr::platform {

const boot_info& info() noexcept { return detail::boot; }
const devicetree::blob& tree() noexcept { return *detail::parsed_tree; }
memory_provider& memory() noexcept { return detail::provider; }
[[gnu::weak]] extern const std::size_t heap_bytes = 16u << 20;

void print_boot_timing() noexcept {
  const auto& b = detail::boot;
  print("boot: entry at %llu us after reset, platform %llu us\n",
        static_cast<unsigned long long>(detail::us(b.counter_entry)),
        static_cast<unsigned long long>(detail::us(b.counter_ready - b.counter_entry)));
}

} // namespace vtr::platform

using namespace vtr::platform;

namespace {
[[noreturn]] void run_main(void*) noexcept {
  detail::setup_memory();
  for (auto* f = __init_array_start; f != __init_array_end; ++f)
    (*f)();
  const auto& b = detail::boot;
  print("vtr: counter %llu kHz, %llu MiB of memory in %zu regions, heap %llu KiB, %u cpu(s), "
        "dtb 0x%llx\n",
        static_cast<unsigned long long>(counter_hz() / 1000),
        static_cast<unsigned long long>(b.memory_bytes >> 20), memory().regions(),
        static_cast<unsigned long long>(heap_bytes >> 10), b.board.cpus,
        static_cast<unsigned long long>(b.dtb));
  detail::boot.counter_ready = cpu::counter();
  cpu::irq_enable();
  finish(app_main());
}
} // namespace

extern "C" void vtr_kernel_main(std::uint64_t dtb, std::uint64_t entry_el) noexcept {
  namespace a64 = vtr::aarch64;
  auto& boot = detail::boot;
  boot.counter_entry = cpu::counter();
  boot.dtb = dtb;
  boot.entry_el = static_cast<unsigned>(entry_el);
  boot.image_start = reinterpret_cast<std::uint64_t>(__image_start);
  boot.image_end = reinterpret_cast<std::uint64_t>(__image_end);
  // The tree's size is in its header; parse checks every block against it. Trees past
  // 2 MiB, or one not 8-byte aligned (the boot protocol's rule), are refused: nothing can
  // be printed yet (the console is in the tree), so the run ends with a failed status.
  const auto* p = reinterpret_cast<const std::byte*>(dtb);
  if (!dtb || (dtb & 7))
    detail::early_failure();
  const std::uint32_t total = (std::uint32_t(p[4]) << 24) | (std::uint32_t(p[5]) << 16) |
                              (std::uint32_t(p[6]) << 8) | std::uint32_t(p[7]);
  const auto parsed = vtr::devicetree::blob::parse({p, total <= (2u << 20) ? total : 0u});
  if (!parsed)
    detail::early_failure();
  detail::parsed_tree = *parsed;
  boot.dtb_size = total;
  boot.board = vtr::platform::board::describe(*detail::parsed_tree);
  a64::init_counter();
  detail::console_setup(); // maps the console's registers in the tables to come

  print("\nvtr: AArch64 kernel-image platform (entered at EL%u, running at EL%u)\n", boot.entry_el,
        cpu::current_el());
  if (boot.board.problem)
    vtr::panic(boot.board.problem);
  if (cpu::current_el() != 1)
    vtr::panic("the image must run at EL1");
  if (boot.board.memory_count == 0)
    vtr::panic("the device tree has no memory");

  detail::map_memory();
  a64::machine_description m = detail::machine_for(boot.board);
  a64::setup(m, {reinterpret_cast<std::uint64_t>(__text_start),
                 reinterpret_cast<std::uint64_t>(__rodata_start),
                 reinterpret_cast<std::uint64_t>(__data_start),
                 reinterpret_cast<std::uint64_t>(__image_end)});
  detail::board_setup();
  a64::run_on_main_stack(&run_main, nullptr);
}
