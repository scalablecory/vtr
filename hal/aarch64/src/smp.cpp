// Starting the other cores (decision 0037): PSCI CPU_ON into vtr_a64_secondary_entry, or a
// spin-table release into vtr_a64_spin_entry (which loads its ap_state and goes on to the
// same entry); the entry first brings a core entered at EL2 to EL1, as the boot core's
// entry does (PSCI starts cores at the highest non-secure EL, EL2 where the CPU has it,
// and a spin table releases them where the firmware left them); both run with the MMU
// and caches off, take the boot
// core's translation, vectors and SCTLR, then their own stacks, and call vtr_a64_ap_main.
// In its own file so an image that never calls start_cores links none of it.
#include "core_setup.hpp"
#include <atomic>
#include <new>

namespace vtr::aarch64::detail {
namespace {
// The core's state, in the last page of its memory. The first seven fields are read by
// the entry with the MMU off (so as device memory: aligned 64-bit loads only); start_cores
// cleans them to the point of coherency.
struct ap_state {
  std::uint64_t mair, tcr, ttbr0, vbar, sctlr, exception_top, main_top;
  core_block block;
  core_entry entry;
  void* arg;
};
static_assert(sizeof(ap_state) <= 4096);
static_assert(__builtin_offsetof(ap_state, main_top) == 48);

// Each core's window (stack_window + index MiB): a guard page, the main stack, a guard
// page, the exception stack. Window 0, unused by stacks, holds the spin-table pages.
constexpr std::uint64_t window_stride = 1u << 20, main_offset = 4096,
                        exception_offset = main_offset + main_stack_bytes + 4096;
static_assert(exception_offset + exception_stack_bytes <= window_stride);
constexpr unsigned release_windows = 16;

std::atomic<unsigned> answered{0};
} // namespace

// The ap_state of the core being released from a spin table (the firmware's loop passes
// it nothing): written and cleaned before each release, read by the entry with the MMU off.
extern "C" {
alignas(64) std::uint64_t vtr_a64_spin_context = 0;
}

extern "C" void vtr_a64_secondary_entry() noexcept;
extern "C" void vtr_a64_spin_entry() noexcept;
extern "C" char vtr_a64_secondary_entry_end[];
asm(R"(
  .text
  .balign 64
  .globl vtr_a64_spin_entry, vtr_a64_secondary_entry, vtr_a64_secondary_entry_end
vtr_a64_spin_entry:           // released from a spin table: EL2 or EL1, MMU off, x0 not ours
  msr daifset, #0xf
  adrp x0, vtr_a64_spin_context
  ldr x0, [x0, :lo12:vtr_a64_spin_context]
  b vtr_a64_secondary_entry

vtr_a64_secondary_entry:      // x0: the ap_state (PSCI's context id); EL2 or EL1, MMU off
  msr daifset, #0xf           // PSCI CPU_ON enters at the highest non-secure EL there is
  mrs x1, CurrentEL
  lsr x1, x1, #2
  and x1, x1, #3
  cmp x1, #3
  b.eq 3f                     // EL3: not a firmware this platform runs under
  cmp x1, #2
  b.ne 2f
  mov x1, #(1 << 31)          // HCR_EL2.RW: EL1 runs AArch64; nothing trapped to EL2
  msr hcr_el2, x1
  mrs x1, cnthctl_el2
  orr x1, x1, #3              // EL1PCTEN, EL1PCEN
  msr cnthctl_el2, x1
  msr cntvoff_el2, xzr
  mov x1, #0x33ff             // CPTR_EL2: RES1 bits only (FP and SIMD not trapped)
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
  adr x1, 2f
  msr elr_el2, x1
  eret                        // x0 is kept: EL1 with the same ap_state
3:
  wfe
  b 3b
2:                            // EL1
  msr daifset, #0xf
  ldr x1, [x0, #0]
  msr mair_el1, x1
  ldr x1, [x0, #8]
  msr tcr_el1, x1
  ldr x1, [x0, #16]
  msr ttbr0_el1, x1
  ldr x1, [x0, #24]
  msr vbar_el1, x1
  mov x1, #(3 << 20)          // CPACR_EL1.FPEN: FP and SIMD at EL1 (compiled code uses them)
  msr cpacr_el1, x1
  isb
  tlbi vmalle1
  dsb nsh
  isb
  ldr x1, [x0, #32]
  msr sctlr_el1, x1           // the boot core's: MMU and caches on, alignment checks off
  isb
  ldr x1, [x0, #40]
  msr spsel, #1
  mov sp, x1                  // SP_EL1: the exception stack
  ldr x1, [x0, #48]
  msr spsel, #0
  mov sp, x1                  // SP_EL0: the main stack
  mov x29, #0
  mov x30, #0
  b vtr_a64_ap_main
vtr_a64_secondary_entry_end:
)");

// The first C++ a started core runs, on its own stacks, interrupts masked.
extern "C" [[noreturn]] void vtr_a64_ap_main(ap_state* s) noexcept {
  enter_core_block(s->block);
  const auto& d = description();
  cpu::timer_control(0);
  if (d.gicd && d.gicc) {
    auto& g = gic();
    g.init_cpu();
    const std::uint8_t mask = g.this_cpu_mask();
    s->block.gic_mask = mask;
    for (std::uint32_t i = 0; i < s->block.spi_count; ++i)
      g.route(s->block.spi_first + i, mask);
    g.enable(d.timer_ppi); // banked: this core's timer
    g.enable(doorbell_sgi);
  } else if (d.core_init) {
    d.core_init(s->block.mpidr);
  }
  answered.store(s->block.index, std::memory_order_release);
  cpu::irq_enable();
  s->entry(s->block.index, s->arg);
  cpu::irq_disable();
  for (;;)
    cpu::wfi();
}

namespace {
// PSCI CPU_ON (SMC64 0xc4000003): 0 on success, a negative PSCI error otherwise.
std::int64_t psci_cpu_on(std::uint64_t mpidr, std::uint64_t entry, std::uint64_t context) noexcept {
  register std::uint64_t x0 asm("x0") = 0xc4000003;
  register std::uint64_t x1 asm("x1") = mpidr;
  register std::uint64_t x2 asm("x2") = entry;
  register std::uint64_t x3 asm("x3") = context;
  if (description().psci_hvc)
    asm volatile("hvc #0"
                 : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
                 :
                 : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
                   "x16", "x17", "memory");
  else
    asm volatile("smc #0"
                 : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
                 :
                 : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
                   "x16", "x17", "memory");
  return static_cast<std::int64_t>(x0);
}

// Cleans [p, p + n) to the point of coherency, for a core reading it with its MMU off.
void clean_to_poc(const void* p, std::size_t n) noexcept { clean_dcache(p, n); }

// Where to write a spin-table release address: through the identity map if its page is
// mapped (RAM the tree reserved), else through a device page in window 0 (the Pi's spin
// tables are in the first page, which stays unmapped so that null faults). Null if no
// window is left.
volatile std::uint64_t* release_slot(std::uint64_t release, bool& cached) noexcept {
  auto& m = map();
  cached = static_cast<bool>(m.lookup(release));
  if (cached)
    return reinterpret_cast<volatile std::uint64_t*>(release);
  const std::uint64_t page = release & ~std::uint64_t{4095};
  for (unsigned k = 0; k < release_windows; ++k) {
    const std::uint64_t va = stack_window + k * 4096;
    if (const auto pa = m.translate(va)) {
      if (*pa == page)
        return reinterpret_cast<volatile std::uint64_t*>(va + (release & 4095));
      continue;
    }
    if (!m.map_window(va, va + 4096, page, {memory::device, true, false}))
      return nullptr;
    cpu::dsb_ishst();
    cpu::isb();
    return reinterpret_cast<volatile std::uint64_t*>(va + (release & 4095));
  }
  return nullptr;
}

// Releases a core waiting in the firmware's spin loop on `release` (an 8-byte aligned
// address): Linux's protocol, the entry's address stored, cleaned, then SEV.
bool spin_release(std::uint64_t release, ap_state* s) noexcept {
  if (release & 7)
    return false;
  bool cached = false;
  volatile std::uint64_t* slot = release_slot(release, cached);
  if (!slot)
    return false;
  vtr_a64_spin_context = reinterpret_cast<std::uint64_t>(s);
  clean_to_poc(&vtr_a64_spin_context, sizeof vtr_a64_spin_context);
  *slot = reinterpret_cast<std::uint64_t>(&vtr_a64_spin_entry);
  if (cached)
    clean_to_poc(const_cast<const std::uint64_t*>(slot), 8);
  cpu::dsb_sy();
  asm volatile("sev" ::: "memory");
  return true;
}

bool await_answer(unsigned index, std::uint64_t ms) noexcept {
  const auto until = counter_clock{}.now().ns + static_cast<std::int64_t>(ms * 1'000'000);
  do {
    if (answered.load(std::memory_order_acquire) == index)
      return true;
    cpu::pause();
  } while (counter_clock{}.now().ns < until);
  return answered.load(std::memory_order_acquire) == index;
}
} // namespace
} // namespace vtr::aarch64::detail

namespace vtr::aarch64 {

unsigned start_cores(const core_spec* cores, unsigned count, core_entry entry, void* arg) noexcept {
  using namespace detail;
  VTR_ASSERT(this_core() == 0 && !other_cores_started);
  if (count == 0)
    return 0;
  if (count > max_started_cores)
    count = max_started_cores;
  share_console(); // before any other core can print
  // The SPIs, shared out by index: the boot core keeps the first share.
  const std::uint32_t total = boot_core().spi_count;
  const std::uint32_t share = total / (count + 1);
  boot_core().spi_count = share;

  // Every mapping before any core runs: each core's stacks in its window.
  const mapping rw{memory::normal, true, false};
  for (unsigned i = 0; i < count; ++i) {
    std::byte* mem = cores[i].memory;
    VTR_ASSERT(mem && !(reinterpret_cast<std::uintptr_t>(mem) & 0xfff));
    const std::uint64_t w = stack_window + (i + 1) * window_stride;
    const auto phys = reinterpret_cast<std::uint64_t>(mem);
    if (!map().map_window(w + main_offset, w + main_offset + main_stack_bytes, phys, rw) ||
        !map().map_window(w + exception_offset, w + exception_offset + exception_stack_bytes,
                          phys + main_stack_bytes, rw))
      panic("page tables: no room for a started core's stacks");
  }
  cpu::dsb_ishst(); // new entries only: visible to walks after the barrier
  cpu::isb();

  ap_state boot_params{};
  boot_params.mair = mair_value;
  boot_params.tcr = tcr_value();
  boot_params.ttbr0 = VTR_AARCH64_MRS("ttbr0_el1");
  boot_params.vbar = VTR_AARCH64_MRS("vbar_el1");
  boot_params.sctlr = VTR_AARCH64_MRS("sctlr_el1");
  // The entry code is fetched with the MMU off too.
  clean_to_poc(reinterpret_cast<const void*>(&vtr_a64_spin_entry),
               static_cast<std::size_t>(vtr_a64_secondary_entry_end -
                                        reinterpret_cast<const char*>(&vtr_a64_spin_entry)));

  unsigned next = 1;
  for (unsigned i = 0; i < count; ++i) {
    // The window is the core's position in `cores`; the index, its order of answering.
    const std::uint64_t w = stack_window + (i + 1) * window_stride;
    auto* s = new (cores[i].memory + main_stack_bytes + exception_stack_bytes) ap_state{};
    *s = boot_params;
    s->exception_top = w + exception_offset + exception_stack_bytes;
    s->main_top = w + main_offset + main_stack_bytes;
    s->block.index = next;
    s->block.mpidr = cores[i].mpidr;
    s->block.stack_guard = w;
    s->block.stack_bytes = main_stack_bytes;
    s->block.fatal_top = s->exception_top;
    s->block.spi_first = boot_core().spi_first + next * share;
    s->block.spi_count = share;
    s->entry = entry;
    s->arg = arg;
    clean_to_poc(s, sizeof(ap_state));
    core_blocks[next] = &s->block; // counted in running_cores when start_cores returns
    bool on = false;
    if (cores[i].release)
      on = spin_release(cores[i].release, s);
    else if (description().psci)
      on = psci_cpu_on(cores[i].mpidr, reinterpret_cast<std::uint64_t>(&vtr_a64_secondary_entry),
                       reinterpret_cast<std::uint64_t>(s)) == 0;
    if (on && await_answer(next, 2000)) {
      other_cores_started = true;
      ++next;
    } else if (on) {
      // On, but silent: it may still run, so its share and window are not reused.
      panic("a started core did not reach its entry");
    }
  }
  __atomic_store_n(&running_cores, next, __ATOMIC_RELEASE);
  return next - 1;
}

} // namespace vtr::aarch64
