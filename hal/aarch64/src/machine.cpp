// The AArch64 machine: page tables, stacks, exceptions, the GIC, the generic timer, power.
#include "core_setup.hpp"
#include <new>
#include <vtr/time/tick_scale.hpp>

namespace vtr::aarch64 {
namespace detail {
bool other_cores_started = false;
core_block* core_blocks[1 + max_started_cores] = {};
unsigned running_cores = 1;

namespace {
// --- state (nothing here has a constructor that runs at load: all constant-initialized
// or built in place by setup) ---
machine_description desc{};
time::tick_scale scale{};
std::uint64_t counter_frequency = 0;
std::uint64_t tcr = 0;
alignas(gic_type) std::byte gic_storage[sizeof(gic_type)];
gic_type* gicp = nullptr;
gic::msi_frame v2m{};
core_block boot{};
bool semihost_probe = false;

// Page tables: 64 tables (256 KiB). RAM takes one level-1 table per 512 GiB plus level-2
// tables only where a region does not fill whole GiBs; the image's pages, the guard page
// and device registers take a few more.
constexpr std::size_t table_pool_size = 64;
alignas(4096) table table_pool[table_pool_size];
alignas(identity_map) std::byte map_storage[sizeof(identity_map)];
identity_map* tables = nullptr;

// Stacks: the main stack with its guard page below, and the exception stack.
alignas(4096) std::byte main_stack[4096 + main_stack_bytes];
alignas(16) std::byte exception_stack[exception_stack_bytes];
std::uint64_t guard_page() noexcept { return reinterpret_cast<std::uint64_t>(main_stack); }
} // namespace

identity_map& map() noexcept {
  if (!tables)
    tables = new (map_storage) identity_map(std::span<table>(table_pool, table_pool_size));
  return *tables;
}
gic_type& gic() noexcept { return *gicp; }
const gic::msi_frame& msi_frame() noexcept { return v2m; }
const machine_description& description() noexcept { return desc; }
std::uint64_t tcr_value() noexcept { return tcr; }
core_block& boot_core() noexcept { return boot; }

namespace {

constexpr std::uint64_t page_down(std::uint64_t a) noexcept { return a & ~std::uint64_t{4095}; }
constexpr std::uint64_t page_up(std::uint64_t a) noexcept {
  return (a + 4095) & ~std::uint64_t{4095};
}
} // namespace

// Switches translation with the MMU briefly off, so no instruction is fetched through a
// mix of the firmware's and the new configuration (the two may use different table
// levels). With the MMU off the sequence touches no memory; walks are cacheable
// (TCR IRGN0/ORGN0), so the tables written through the cache need no cleaning. A leaf:
// its unwind entry (the .cfi directives) says the caller's frame is untouched.
extern "C" void vtr_a64_switch_translation(std::uint64_t mair, std::uint64_t tcr,
                                           std::uint64_t ttbr0) noexcept;
asm(R"(
  .text
  .balign 16
  .globl vtr_a64_switch_translation
  .type vtr_a64_switch_translation, %function
vtr_a64_switch_translation:
  .cfi_startproc
  mrs x3, sctlr_el1
  bic x4, x3, #1
  dsb sy
  msr sctlr_el1, x4
  isb
  msr mair_el1, x0
  msr tcr_el1, x1
  msr ttbr0_el1, x2
  isb
  tlbi vmalle1
  dsb nsh
  isb
  bic x3, x3, #2          // SCTLR.A off: unaligned accesses to normal memory are allowed
  orr x3, x3, #1          // M, C, I on: a firmware that entered with them off (a direct
  orr x3, x3, #4          // kernel boot) left them clear; after UEFI they are set already
  orr x3, x3, #0x1000
  msr sctlr_el1, x3
  isb
  ret
  .cfi_endproc
  .size vtr_a64_switch_translation, . - vtr_a64_switch_translation

  .globl vtr_a64_switch_stacks
vtr_a64_switch_stacks:      // x0 fn, x1 arg, x2 main stack top, x3 exception stack top
  mov sp, x3                // SP_EL1 (SPSel is 1 here)
  msr spsel, #0
  mov sp, x2                // SP_EL0
  mov x29, #0
  mov x30, #0
  mov x16, x0
  mov x0, x1
  blr x16
1:
  wfi
  b 1b
)");
extern "C" [[noreturn]] void vtr_a64_switch_stacks(void (*fn)(void*), void* arg,
                                                   std::uint64_t main_top,
                                                   std::uint64_t exception_top) noexcept;

namespace {
// The image ran with the data cache off (a direct kernel boot): its relocations, its bss,
// the page tables and the boot stack went to memory around the caches. A line a previous
// stage left for any of those addresses (the boot protocol makes the loader clean the
// image, not invalidate it) would be hit once the caches are on and return what was
// there before: data and table walks alike. Each line of [start, end) is invalidated to
// the point of coherency (DC IVAC, never a clean: a dirty stale line must not be written
// over what is in memory), and the instruction cache too, before the caches go on
// (Linux's head.S does the same for what it writes with the MMU off). Nothing is
// written between this and the switch except the stack, which goes on around the cache.
void invalidate_written_uncached(std::uint64_t start, std::uint64_t end) noexcept {
  const std::uint64_t line = std::uint64_t{4} << ((VTR_AARCH64_MRS("ctr_el0") >> 16) & 0xf);
  for (std::uint64_t a = start & ~(line - 1); a < end; a += line)
    asm volatile("dc ivac, %0" ::"r"(a) : "memory");
  asm volatile("dsb sy\n ic iallu\n dsb nsh\n isb" ::: "memory");
}

// Maps [start, end) as device memory where nothing is mapped yet; false if any page there
// is mapped otherwise (RAM) or the pool runs out. Only invalid entries change, so a live
// table needs no break-before-make: a barrier makes the new entries visible to walks.
bool map_device(std::uint64_t start, std::uint64_t end) noexcept {
  const mapping dev{memory::device, true, false};
  auto& m = map();
  if (!m.absent_or(start, end, dev))
    return false;
  for (std::uint64_t a = start; a < end;) {
    if (m.lookup(a)) {
      a += 4096;
      continue;
    }
    std::uint64_t e = a;
    while (e < end && !m.lookup(e))
      e += 4096;
    if (!m.map(a, e, dev))
      return false;
    a = e;
  }
  cpu::dsb_ishst();
  cpu::isb();
  return true;
}

// Maps [start, end) Normal Non-cacheable where nothing is mapped yet, as map_device does
// device memory (mirrored from map_device: change both).
bool map_non_cacheable(std::uint64_t start, std::uint64_t end) noexcept {
  const mapping nc{memory::normal_nc, true, false};
  auto& m = map();
  if (!m.absent_or(start, end, nc))
    return false;
  for (std::uint64_t a = start; a < end;) {
    if (m.lookup(a)) {
      a += 4096;
      continue;
    }
    std::uint64_t e = a;
    while (e < end && !m.lookup(e))
      e += 4096;
    if (!m.map(a, e, nc))
      return false;
    a = e;
  }
  cpu::dsb_ishst();
  cpu::isb();
  return true;
}

[[noreturn]] void fatal(const exception_frame& f, std::uint64_t kind) noexcept;

// Wired SPIs (bind_spi): an entry is claimed by an atomic increment of wired_used, filled,
// then published by its id (0: not yet); the handler reads ids with acquire.
struct wired_line {
  std::uint32_t id = 0;
  std::uint32_t core = 0;
  std::uint32_t line = 0;
  bool level = false;
};
wired_line wired[max_wired];
unsigned wired_used = 0;

void raise_line(core_block& b, std::uint64_t bits) noexcept {
  if (b.pending_word)
    __atomic_fetch_or(b.pending_word, bits, __ATOMIC_RELEASE);
}

void handle_irq() noexcept {
  core_block* const b = this_core_block(); // the core the interrupt was routed to
  gic::take_pending(
      *gicp, desc.timer_ppi, b->spi_first, b->spi_count, b->counts,
      [] {
        // The wakeup is the point; the run loop fires the timers. Masking deasserts the
        // level-sensitive line until the next wait arms it again.
        cpu::timer_control(cpu::timer_enable | cpu::timer_imask);
      },
      [b](std::uint32_t line) { raise_line(*b, std::uint64_t{1} << line); },
      [b](std::uint32_t id) { return claim_interrupt(*b, id); });
}
} // namespace

void take_doorbell(core_block& b) noexcept {
  if (!b.pending_word)
    return; // kept until set_interrupt_sink gives the core a sink
  const std::uint64_t bits = __atomic_exchange_n(&b.doorbell, 0, __ATOMIC_ACQUIRE);
  if (bits)
    raise_line(b, bits);
}

bool claim_interrupt(core_block& b, std::uint32_t id) noexcept {
  if (id == doorbell_sgi) {
    take_doorbell(b);
    return true;
  }
  if (id < gic::first_spi)
    return false;
  const unsigned n = __atomic_load_n(&wired_used, __ATOMIC_ACQUIRE);
  for (unsigned i = 0; i < n && i < max_wired; ++i) {
    if (__atomic_load_n(&wired[i].id, __ATOMIC_ACQUIRE) != id)
      continue;
    const wired_line& w = wired[i];
    if (w.core != b.index)
      return false; // bound on another core: misrouted
    if (w.level)
      gicp->disable(id); // until rearm_spi: the device still holds the line
    raise_line(b, std::uint64_t{1} << w.line);
    return true;
  }
  return false;
}

extern "C" void vtr_a64_exception(exception_frame* f, std::uint64_t kind) noexcept {
  const std::uint64_t group = kind / 4, type = kind % 4;
  if (group == 0 && type == 1 && gicp) {
    handle_irq();
    return;
  }
  if (group == 0 && type == 1 && desc.irq) {
    desc.irq(); // a board controller without a GIC
    return;
  }
  // A semihosting call (HLT #0xf000) on a machine without semihosting is an undefined
  // instruction (EC 0): semihosting_exit asked to have it skipped.
  if (type == 0 && group <= 1 && semihost_probe && (f->esr >> 26) == 0) {
    f->elr += 4;
    semihost_probe = false;
    return;
  }
  fatal(*f, kind);
}

// What the vectors call: the handler above, unless the image defines its own route
// (interrupt_hook.hpp), which runs the image's hook and then calls the handler. A weak
// alias, so an image without a hook has the same code as with a direct call.
extern "C" [[gnu::weak, gnu::alias("vtr_a64_exception")]] void
vtr_a64_route(exception_frame* f, std::uint64_t kind) noexcept;

namespace {
const char* class_name(std::uint64_t ec) noexcept {
  switch (ec) {
  case 0x00:
    return "undefined instruction";
  case 0x07:
    return "SIMD or floating point trapped";
  case 0x15:
    return "SVC";
  case 0x18:
    return "system register access trapped";
  case 0x20:
  case 0x21:
    return "instruction abort";
  case 0x22:
    return "PC alignment fault";
  case 0x24:
  case 0x25:
    return "data abort";
  case 0x26:
    return "SP alignment fault";
  case 0x2f:
    return "SError";
  case 0x3c:
    return "BRK";
  default:
    return "exception";
  }
}

void fatal(const exception_frame& f, std::uint64_t kind) noexcept {
  static const char* const kinds[4] = {"sync", "irq", "fiq", "serror"};
  const std::uint64_t ec = f.esr >> 26, iss = f.esr & 0x1ffffff, fsc = iss & 0x3f;
  const bool abort = ec == 0x20 || ec == 0x21 || ec == 0x24 || ec == 0x25;
  const bool translation = (fsc & 0x3c) == 0x04, permission = (fsc & 0x3c) == 0x0c;
  const core_block* b = this_core_block();
  const std::uint64_t guard = b->stack_guard;
  if (abort && f.far >= guard && f.far < guard + 4096) {
    if (b->index == 0)
      print("vtr: stack overflow (main stack, %llu KiB)\n",
            static_cast<unsigned long long>(b->stack_bytes / 1024));
    else
      print("vtr: stack overflow (core %u stack, %llu KiB)\n", b->index,
            static_cast<unsigned long long>(b->stack_bytes / 1024));
  } else if (abort && translation && f.far < 0x10000)
    print("vtr: null pointer dereference\n");
  else if ((ec == 0x24 || ec == 0x25) && permission && (iss & (1u << 6)))
    print("vtr: write to a read-only page\n");
  else if ((ec == 0x20 || ec == 0x21) && permission)
    print("vtr: execution of a no-execute page\n");
  print("vtr exception %s %s%s (EC 0x%llx, ESR 0x%llx) at ELR 0x%llx, FAR 0x%llx, SP 0x%llx\n",
        kinds[kind % 4], class_name(ec), kind / 4 == 1 ? " in a handler" : "",
        static_cast<unsigned long long>(ec), static_cast<unsigned long long>(f.esr),
        static_cast<unsigned long long>(f.elr), static_cast<unsigned long long>(f.far),
        static_cast<unsigned long long>(f.sp));
  for (int i = 0; i < 30; i += 2)
    print("  x%-2d %016llx  x%-2d %016llx\n", i, static_cast<unsigned long long>(f.x[i]), i + 1,
          static_cast<unsigned long long>(f.x[i + 1]));
  print("  x30 %016llx\n", static_cast<unsigned long long>(f.x[30]));
  vtr::panic("unhandled exception");
}
} // namespace
} // namespace detail

// --- time ----------------------------------------------------------------------------------
void init_counter() noexcept {
  const std::uint64_t hz = cpu::counter_hz();
  if (hz < 1000 || hz > 10'000'000'000ull)
    vtr::panic("generic timer frequency (CNTFRQ_EL0) out of range");
  detail::counter_frequency = hz;
  detail::scale = time::tick_scale::from_hz(hz);
}
std::uint64_t counter_hz() noexcept { return detail::counter_frequency; }
std::uint64_t counter_to_ns(std::uint64_t ticks) noexcept { return detail::scale.to_ns(ticks); }
time::instant counter_clock::now() const noexcept {
  return time::instant{static_cast<std::int64_t>(detail::scale.to_ns(cpu::counter()))};
}

// --- memory and setup ------------------------------------------------------------------------
bool map_ram(std::uint64_t start, std::uint64_t pages) noexcept {
  if (pages == 0 || start >= max_mapped_ram || pages > (max_mapped_ram - start) / 4096)
    return false;
  return detail::map().map(start, start + pages * 4096, {memory::normal, true, false});
}

volatile void* map_mmio(phys_addr at, std::uint64_t size) noexcept {
  const std::uint64_t phys = at.value;
  if (size == 0 || phys + size < phys || phys + size > identity_map::max_address)
    return nullptr;
  if (!detail::map_device(detail::page_down(phys), detail::page_up(phys + size)))
    return nullptr;
  return reinterpret_cast<volatile void*>(phys);
}

volatile void* map_write_combining(phys_addr at, std::uint64_t size) noexcept {
  const std::uint64_t phys = at.value;
  if (size == 0 || phys + size < phys || phys + size > identity_map::max_address)
    return nullptr;
  if (!detail::map_non_cacheable(detail::page_down(phys), detail::page_up(phys + size)))
    return nullptr;
  // Lines the firmware left in the caches through its own write-back mapping of the range:
  // written back and dropped now (DC CIVAC by this mapping's address applies to any line of
  // the physical address), so none is evicted later over what is stored through this one.
  clean_invalidate_dcache(reinterpret_cast<const void*>(phys), size);
  return reinterpret_cast<volatile void*>(phys);
}

bool page_non_cacheable(std::uint64_t addr) noexcept {
  const auto t = detail::map().lookup(addr);
  return t && t->attrs.type == memory::normal_nc;
}

void setup(const machine_description& m, const image_layout& image) noexcept {
  using namespace detail;
  desc = m;
  enter_core_block(boot);
  core_blocks[0] = &boot;
  boot.stack_guard = guard_page();
  boot.stack_bytes = main_stack_bytes;
  boot.mpidr = VTR_AARCH64_MRS("mpidr_el1") & 0xff00ffffffull;
  const bool has_gic = m.gicd && m.gicc;
  if (!has_gic && !m.irq)
    vtr::panic("no GICv2 in the device tree");
  const std::uint64_t mmfr0 = VTR_AARCH64_MRS("id_aa64mmfr0_el1");
  if (((mmfr0 >> 28) & 0xf) == 0xf)
    vtr::panic("the CPU lacks the 4 KiB translation granule");
  init_counter();
  VTR_AARCH64_MSR("vbar_el1", reinterpret_cast<std::uint64_t>(vtr_a64_vectors));
  cpu::isb();

  auto& t = map();
  const bool ok = t.map(image.text_start, image.rodata_start, {memory::normal, false, true}) &&
                  t.map(image.rodata_start, image.data_start, {memory::normal, false, false}) &&
                  t.unmap(guard_page(), guard_page() + 4096) &&
                  (!m.uart || map_device(page_down(m.uart), page_down(m.uart) + 4096)) &&
                  (!has_gic || map_device(page_down(m.gicd), page_down(m.gicd) + 0x10000)) &&
                  (!has_gic || map_device(page_down(m.gicc), page_down(m.gicc) + 0x2000)) &&
                  (!m.v2m || map_device(page_down(m.v2m), page_down(m.v2m) + 4096));
  if (!ok)
    vtr::panic("page tables: the image or a device does not fit (table pool or address)");

  // TCR_EL1: T0SZ 16 (48-bit), walks inner and outer write-back cacheable and inner
  // shareable, 4 KiB granule, TTBR1 walks disabled (EPD1), IPS = the CPU's PARange
  // (at most 48 bits: the tables use no larger addresses).
  const std::uint64_t parange = (mmfr0 & 0xf) > 5 ? 5 : (mmfr0 & 0xf);
  tcr = 16 | (1ull << 8) | (1ull << 10) | (3ull << 12) | (0ull << 14) | (1ull << 23) |
        (parange << 32);
  cpu::dsb_ish();
  if (!(VTR_AARCH64_MRS("sctlr_el1") & 4))
    invalidate_written_uncached(image.text_start, image.end);
  vtr_a64_switch_translation(mair_value, tcr, t.root());

  if (!has_gic) {
    cpu::timer_control(0); // the board's controller routes it (machine_description::irq)
    return;
  }
  gicp = new (gic_storage) gic_type(bus(m.gicd), bus(m.gicc));
  gicp->init();
  boot.gic_mask = gicp->this_cpu_mask();
  cpu::timer_control(0);
  gicp->enable(m.timer_ppi);
  gicp->enable(doorbell_sgi);
  if (m.v2m) {
    v2m = gic::msi_frame::probe(bus(m.v2m));
    const std::uint32_t n = v2m.count < msi_lines ? v2m.count : msi_lines;
    for (std::uint32_t i = 0; i < n; ++i) {
      gicp->set_edge(v2m.base + i, true);
      gicp->enable(v2m.base + i);
    }
    boot.spi_first = v2m.base;
    boot.spi_count = n; // until start_cores shares them out
  }
}

void run_on_main_stack(void (*fn)(void*), void* arg) noexcept {
  const auto main_top =
      reinterpret_cast<std::uint64_t>(detail::main_stack + sizeof detail::main_stack);
  const auto exc_top =
      reinterpret_cast<std::uint64_t>(detail::exception_stack + sizeof detail::exception_stack);
  // Before this, SP_EL1 is the firmware's stack and exceptions on it (the semihosting
  // probe) return: only from here is one taken on SP_EL1 fatal.
  detail::boot.fatal_top = exc_top;
  detail::vtr_a64_switch_stacks(fn, arg, main_top, exc_top);
}

// --- interrupts ----------------------------------------------------------------------------
void set_interrupt_sink(exec::interrupt_sink* sink) noexcept {
  static_assert(sizeof(std::atomic<std::uint64_t>) == sizeof(std::uint64_t));
  auto* b = detail::this_core_block();
  b->pending_word = sink ? reinterpret_cast<std::uint64_t*>(&sink->pending_word()) : nullptr;
  detail::take_doorbell(*b); // lines rung before the core had a sink
}
msi_message msi_for_line(unsigned line) noexcept {
  const auto* b = detail::this_core_block();
  if (line >= msi_lines || line >= b->spi_count)
    return {dma_addr{0}, 0};
  // The GICv2m frame's doorbell, at the same address for devices (coherent identity).
  return {dma_addr{detail::desc.v2m + gic::v2m::setspi_ns}, b->spi_first + line};
}
unsigned gic_lines::lines() const noexcept { return detail::this_core_block()->spi_count; }
void self_interrupt(unsigned line) noexcept {
  VTR_ASSERT(line < msi_lines);
  const auto* b = detail::this_core_block();
  if (detail::gicp && line < b->spi_count)
    detail::gicp->set_pending(b->spi_first + line);
  else
    (void)interrupt_core(b->index, line);
}

bool interrupt_core(unsigned core, unsigned line) noexcept {
  using namespace detail;
  if (core >= __atomic_load_n(&running_cores, __ATOMIC_ACQUIRE) || line >= msi_lines)
    return false;
  core_block& b = *core_blocks[core];
  // Release: the caller's stores are visible to whoever takes the bit (acquire).
  __atomic_fetch_or(&b.doorbell, std::uint64_t{1} << line, __ATOMIC_RELEASE);
  if (gicp) {
    cpu::dsb_ishst(); // the doorbell word before the SGI that announces it
    if (&b == this_core_block())
      return gicp->send_sgi_self(doorbell_sgi);
    return gicp->send_sgi(doorbell_sgi, b.gic_mask);
  }
  if (desc.wake) {
    cpu::dsb_ishst();
    desc.wake(b.mpidr);
    return true;
  }
  return false;
}

bool bind_spi(std::uint32_t id, unsigned line) noexcept {
  return detail::bind_wired(id, line, /*edge=*/true);
}
bool detail::bind_wired(std::uint32_t id, unsigned line, bool edge) noexcept {
  if (!gicp || id < gic::first_spi || id >= gicp->lines() || line >= msi_lines)
    return false;
  if (v2m.count && id >= v2m.base && id - v2m.base < v2m.count)
    return false; // an MSI line
  const unsigned n = __atomic_load_n(&wired_used, __ATOMIC_ACQUIRE);
  for (unsigned i = 0; i < n && i < max_wired; ++i)
    if (__atomic_load_n(&wired[i].id, __ATOMIC_ACQUIRE) == id)
      return false;
  const unsigned slot = __atomic_fetch_add(&wired_used, 1, __ATOMIC_ACQ_REL);
  if (slot >= max_wired) {
    __atomic_store_n(&wired_used, max_wired, __ATOMIC_RELEASE);
    return false;
  }
  const core_block& b = *this_core_block();
  wired[slot].core = b.index;
  wired[slot].line = line;
  wired[slot].level = !edge;
  __atomic_store_n(&wired[slot].id, id, __ATOMIC_RELEASE);
  gicp->disable(id);
  gicp->set_edge(id, edge);
  if (b.gic_mask)
    gicp->route(id, b.gic_mask);
  gicp->enable(id);
  return true;
}

void rearm_spi(unsigned line) noexcept {
  using namespace detail;
  if (!gicp)
    return;
  const auto& b = *this_core_block();
  const unsigned n = __atomic_load_n(&wired_used, __ATOMIC_ACQUIRE);
  for (unsigned i = 0; i < n && i < max_wired; ++i) {
    const std::uint32_t id = __atomic_load_n(&wired[i].id, __ATOMIC_ACQUIRE);
    if (id && wired[i].core == b.index && wired[i].line == line && wired[i].level)
      gicp->enable(id);
  }
}
interrupt_counts interrupts_taken() noexcept { return detail::this_core_block()->counts; }
void timer_interrupt() noexcept {
  // As the GIC path does: masking deasserts the level-sensitive line until the next wait.
  cpu::timer_control(cpu::timer_enable | cpu::timer_imask);
  ++detail::this_core_block()->counts.timer;
}
void device_interrupt(unsigned line) noexcept {
  auto* b = detail::this_core_block();
  if (line >= 64) {
    ++b->counts.foreign;
    return;
  }
  ++b->counts.device;
  if (b->pending_word)
    __atomic_fetch_or(b->pending_word, std::uint64_t{1} << line, __ATOMIC_RELEASE);
}
void doorbell_interrupt() noexcept {
  auto* b = detail::this_core_block();
  ++b->counts.device;
  detail::take_doorbell(*b);
}
void foreign_interrupt() noexcept { ++detail::this_core_block()->counts.foreign; }
void spurious_interrupt() noexcept { ++detail::this_core_block()->counts.spurious; }
unsigned this_core() noexcept { return detail::this_core_block()->index; }
std::uint64_t this_mpidr() noexcept { return detail::this_core_block()->mpidr; }

void idle_source::wait(time::instant deadline) noexcept {
  std::uint64_t armed = ~std::uint64_t{0};
  if (deadline != time::instant::max()) {
    const auto ns = deadline.ns <= 0 ? 0 : static_cast<std::uint64_t>(deadline.ns);
    const std::uint64_t target = detail::scale.deadline_tick(ns);
    const std::uint64_t now = cpu::counter();
    armed = target > now ? target : now + 1;
    cpu::timer_set_compare(armed);
    cpu::timer_control(cpu::timer_enable);
  } else {
    cpu::timer_control(0);
  }
  cpu::irq_disable();
  const std::uint64_t* pending = detail::this_core_block()->pending_word;
  const bool raised = pending && __atomic_load_n(pending, __ATOMIC_ACQUIRE) != 0;
  if (raised || cpu::counter() >= armed) {
    cpu::irq_enable();
    return;
  }
  // WFI wakes on a pending interrupt even while it is masked; unmasking then takes it.
  cpu::dsb_sy();
  cpu::wfi();
  cpu::irq_enable();
}

// --- power ---------------------------------------------------------------------------------
namespace {
void psci_call(std::uint64_t function) noexcept {
  if (!detail::desc.psci)
    return;
  register std::uint64_t x0 asm("x0") = function;
  if (detail::desc.psci_hvc)
    asm volatile("hvc #0"
                 : "+r"(x0)
                 :
                 : "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13",
                   "x14", "x15", "x16", "x17", "memory");
  else
    asm volatile("smc #0"
                 : "+r"(x0)
                 :
                 : "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13",
                   "x14", "x15", "x16", "x17", "memory");
}
} // namespace
void system_off() noexcept { psci_call(0x84000008); }
void system_reset() noexcept { psci_call(0x84000009); }

void semihosting_exit(std::uint32_t status) noexcept {
  // SYS_EXIT (0x18) with a parameter block in AArch64: the reason
  // ADS_ApplicationExit (0x20026) and the exit code.
  std::uint64_t block[2] = {0x20026, status};
  detail::semihost_probe = true;
  register std::uint64_t x0 asm("x0") = 0x18;
  register std::uint64_t* x1 asm("x1") = block;
  asm volatile("hlt #0xf000" : "+r"(x0) : "r"(x1) : "memory");
  detail::semihost_probe = false;
}

} // namespace vtr::aarch64
