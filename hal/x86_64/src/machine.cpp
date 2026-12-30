// CPU and machine setup after ExitBootServices: GDT, IDT, identity paging, x2APIC with the
// TSC-deadline timer, the TSC clock and the idle source.
#include "core_setup.hpp"
#include <algorithm>
#include <atomic>
#include <vtr/x86_64/deadline.hpp>
#include <vtr/x86_64/hypervisor.hpp>
#include <vtr/x86_64/local_apic.hpp>
#include <vtr/x86_64/tsc_math.hpp>
#include <vtr/x86_64/x86_64.hpp>

extern "C" char vtr_isr_stubs[];

namespace vtr::x86_64::detail {

enum class page_fault_kind { null, stack_overflow, execute, write_read_only, other };

static_assert(msi_lines == exec::interrupt_source::max_lines,
              "isr.cpp sets one pending bit per MSI vector");
bool other_cores_started = false;

// --- clock ----------------------------------------------------------------------------------
std::uint64_t tsc_frequency = 0;
tsc_scale scale;

namespace {
// KVM's paravirtual clock (pvclock, Linux Documentation/virt/kvm/x86/msr.rst): the
// hypervisor publishes how it converts TSC ticks to nanoseconds, which gives the TSC
// frequency without timing anything. 0 when not under KVM or without the feature.
struct alignas(32) pvclock_time_info {
  std::uint32_t version;
  std::uint32_t pad0;
  std::uint64_t tsc_timestamp;
  std::uint64_t system_time;
  std::uint32_t tsc_to_system_mul;
  std::int8_t tsc_shift;
  std::uint8_t flags;
  std::uint8_t pad[2];
};
pvclock_time_info pvclock; // identity-mapped (the firmware's map or setup_cpu's)

std::uint64_t kvmclock_tsc_hz() noexcept {
  if (!(kvm_features() & (1u << 3)))
    return 0; // no KVM_FEATURE_CLOCKSOURCE2
  constexpr std::uint32_t msr_kvm_system_time_new = 0x4b564d01;
  auto* p = static_cast<volatile pvclock_time_info*>(&pvclock);
  p->version = 0;
  cpu::wrmsr(msr_kvm_system_time_new, reinterpret_cast<std::uint64_t>(&pvclock) | 1);
  std::uint32_t mul = 0;
  std::int8_t shift = 0;
  for (int tries = 0; tries < 1000; ++tries) { // updated before the guest runs again
    const std::uint32_t v = p->version;
    if (v == 0 || (v & 1))
      continue;
    mul = p->tsc_to_system_mul;
    shift = p->tsc_shift;
    if (p->version == v)
      break;
  }
  cpu::wrmsr(msr_kvm_system_time_new, 0); // stop the updates: the page is not kept
  if (mul == 0)
    return 0;
  // ns = ((ticks << shift) * mul) >> 32, so Hz = 1e9 * 2^32 / (mul << shift).
  // 1e9 * 2^32 fits in 64 bits; no 128-bit division (none in this runtime).
  const std::uint64_t base = (std::uint64_t{1'000'000'000} << 32) / mul;
  return kvmclock_hz(base, shift);
}

// The TSC frequency Hyper-V publishes. 0 when not under it, or when this partition may not
// read the register (the read would be a #GP).
std::uint64_t hyperv_tsc_hz() noexcept {
  constexpr std::uint32_t hypervisor_present = 1u << 31; // CPUID leaf 1, ECX
  if (!(cpu::cpuid(1).ecx & hypervisor_present) ||
      cpu::cpuid(hyperv_interface_leaf).eax != hyperv_interface ||
      !(cpu::cpuid(hyperv_features_leaf).eax & hyperv_access_frequencies))
    return 0;
  return plausible_tsc_hz(cpu::rdmsr(hyperv_tsc_frequency_msr));
}
} // namespace

// --- GDT and IDT ------------------------------------------------------------------------------
namespace {
struct [[gnu::packed]] descriptor_pointer {
  std::uint16_t limit;
  std::uint64_t base;
};
// The boot core's GDT, TSS and exception stacks (a started core's are in its own memory).
// 0x18 and 0x20 hold the TSS descriptor (16 bytes in long mode), filled in by load_tss.
alignas(16) gdt_table gdt = {0, gdt_code64, gdt_data, 0, 0};
constexpr std::uint16_t tss_selector = 0x18;
alignas(16) task_state tss{};
enum : unsigned { ist_double_fault = 1, ist_nmi = 2, ist_machine_check = 3 };
alignas(4096) ist_stack ist_stacks[3];
// The boot core's block (vectors.hpp).
core_block boot_core;

struct idt_gate {
  std::uint16_t offset0, selector;
  std::uint8_t ist, type;
  std::uint16_t offset1;
  std::uint32_t offset2, reserved;
};
static_assert(sizeof(idt_gate) == 16);
alignas(16) idt_gate idt[256];
} // namespace

void load_tss(gdt_table& g, task_state& t, ist_stack* ist) noexcept {
  for (unsigned i = 0; i < 3; ++i)
    t.ist[i] = reinterpret_cast<std::uint64_t>(ist[i] + ist_bytes); // grows down
  t.iopb = sizeof(task_state);                                      // no I/O permission bitmap
  const auto base = reinterpret_cast<std::uint64_t>(&t);
  constexpr std::uint64_t limit = sizeof(task_state) - 1;
  g[3] = (limit & 0xffff) | ((base & 0xffffff) << 16) | (0x89ull << 40) // present, 64-bit TSS
         | (((limit >> 16) & 0xf) << 48) | (((base >> 24) & 0xff) << 56);
  g[4] = base >> 32;
  asm volatile("ltr %0" ::"r"(tss_selector) : "memory");
}

void load_idt_shared() noexcept {
  descriptor_pointer p{sizeof idt - 1, reinterpret_cast<std::uint64_t>(idt)};
  asm volatile("lidt %0" ::"m"(p) : "memory");
}

void enter_core_block(core_block& b) noexcept {
  b.self = &b;
  constexpr std::uint32_t ia32_gs_base = 0xc0000101;
  cpu::wrmsr(ia32_gs_base, reinterpret_cast<std::uint64_t>(&b));
}

void load_gdt(gdt_table& g) noexcept {
  descriptor_pointer p{sizeof g - 1, reinterpret_cast<std::uint64_t>(&g)};
  asm volatile(R"(
    lgdt %0
    mov $0x10, %%ax
    mov %%ax, %%ds
    mov %%ax, %%es
    mov %%ax, %%ss
    xor %%eax, %%eax
    mov %%ax, %%fs
    mov %%ax, %%gs
    leaq 1f(%%rip), %%rax
    pushq $0x08
    pushq %%rax
    lretq
  1:
  )" ::"m"(p)
               : "rax", "memory");
}

namespace {
void load_idt() noexcept {
  for (unsigned v = 0; v < 256; ++v) {
    auto a = reinterpret_cast<std::uint64_t>(vtr_isr_stubs + 16 * v);
    idt[v] = {
        static_cast<std::uint16_t>(a),       0x08, 0, 0x8e, static_cast<std::uint16_t>(a >> 16),
        static_cast<std::uint32_t>(a >> 32), 0};
  }
  idt[8].ist = ist_double_fault;
  idt[2].ist = ist_nmi;
  idt[18].ist = ist_machine_check;
  load_idt_shared();
}
} // namespace

// --- paging ------------------------------------------------------------------------------------
// Identity map with 1 GiB pages. Low 4 GiB at boot, plus all RAM. The fourth GiB (device_gib)
// begins uncached, as a PC has its devices there, and map_ram makes the RAM in it write-back;
// map_mmio adds uncached GiB pages on demand, and uncached 4 KiB pages for MMIO inside a GiB
// already mapped write-back.
constexpr std::uint64_t pte_present = 1, pte_write = 2, pte_pwt = 8, pte_pcd = 16, pte_huge = 128,
                        pte_nx = 1ull << 63;
// The PAT bit: bit 12 of a 1 GiB or 2 MiB entry, bit 7 of a 4 KiB one (Intel SDM 3
// 4.5). With PCD and PWT clear it selects PAT entry 4, which map_write_combining sets to
// write-combining; nothing else sets the bit.
constexpr std::uint64_t pte_pat_huge = 1ull << 12, pte_pat_4k = 128;
constexpr std::uint64_t pte_uncached = pte_pcd | pte_pwt;
constexpr std::uint64_t device_gib = 3; // 0xc0000000 to 4 GiB
constexpr unsigned table_pool_size = 32;
alignas(4096) std::uint64_t pml4[512];
alignas(4096) std::uint64_t table_pool[table_pool_size][512];
unsigned tables_used = 0;

// x86_64_page_tables_test has its own.
[[gnu::weak]] void forget_translation(std::uint64_t addr) noexcept {
  asm volatile("invlpg (%0)" ::"r"(addr) : "memory");
}
std::uint64_t* pdpt_for(std::uint64_t gib) noexcept {
  const unsigned i4 = static_cast<unsigned>(gib >> 9);
  VTR_ASSERT(i4 < 256);
  if (!(pml4[i4] & pte_present)) {
    VTR_ASSERT(tables_used < table_pool_size);
    std::uint64_t* t = table_pool[tables_used++];
    pml4[i4] = reinterpret_cast<std::uint64_t>(t) | pte_present | pte_write;
  }
  return reinterpret_cast<std::uint64_t*>(pml4[i4] & ~0xfffull);
}
void map_gib(std::uint64_t gib, bool uncached) noexcept {
  std::uint64_t* pdpt = pdpt_for(gib);
  auto& e = pdpt[gib & 511];
  if (e & pte_present)
    return;
  // No-execute: only the image's text (and the firmware's runtime code) may run, and those
  // are mapped in 4 KiB pages of their own by setup_paging.
  e = (gib << 30) | pte_present | pte_write | pte_huge | pte_nx |
      (uncached ? pte_pcd | pte_pwt : 0);
  forget_translation(gib << 30);
}

// Replaces a huge entry by a table of 512 entries covering the same range with the same
// attributes: `child` is the size of each (2 MiB or 4 KiB). Entries of a 4 KiB table have
// no huge bit (bit 7 is PAT there).
std::uint64_t* split(std::uint64_t& e, std::uint64_t child) noexcept {
  VTR_ASSERT(e & pte_present);
  if (!(e & pte_huge))
    return reinterpret_cast<std::uint64_t*>(e & ~0xfffull & ((1ull << 52) - 1));
  VTR_ASSERT(tables_used < table_pool_size);
  std::uint64_t* t = table_pool[tables_used++];
  const std::uint64_t base = e & ~((child << 9) - 1) & ((1ull << 52) - 1);
  // Another core may hold the huge translation in its TLB (no shootdown here).
  VTR_ASSERT(!other_cores_started);
  // A 2 MiB page's PAT bit (12) is not carried into its 4 KiB pages: a write-combining
  // page split later (map_mmio inside a framebuffer) becomes write-back, which the
  // firmware's MTRRs still make uncached in an MMIO hole. Slower, never wrong.
  const std::uint64_t flags = (e & (0xfff | pte_nx) & ~pte_huge) | (child == 4096 ? 0 : pte_huge);
  for (std::uint64_t i = 0; i < 512; ++i)
    t[i] = (base + i * child) | flags;
  e = reinterpret_cast<std::uint64_t>(t) | pte_present | pte_write;
  return t;
}

// The 4 KiB entry mapping `addr`, splitting the huge pages above it as needed.
std::uint64_t& entry_4k(std::uint64_t addr) noexcept {
  std::uint64_t* pdpt = pdpt_for(addr >> 30);
  std::uint64_t* pd = split(pdpt[(addr >> 30) & 511], 2ull << 20);
  std::uint64_t* pt = split(pd[(addr >> 21) & 511], 4096);
  return pt[(addr >> 12) & 511];
}

void unmap_page(std::uint64_t addr) noexcept {
  VTR_ASSERT(!other_cores_started);
  entry_4k(addr) = 0;
  forget_translation(addr);
}

// The stack the image runs on after ExitBootServices (the firmware's is boot-services
// memory, of a size the image does not choose and with nothing below it). Its lowest page
// is the guard: unmapped, so an overflow faults there instead of writing over .bss.
namespace {
alignas(4096) std::byte main_stack[4096 + main_stack_bytes];
} // namespace

// The guard page below the stack of the core that faulted.
bool in_stack_guard(std::uint64_t addr) noexcept {
  const auto g = this_core_block()->stack_guard;
  return addr >= g && addr < g + 4096;
}

void setup_paging(std::uint64_t ram_end, const image_layout& image) noexcept {
  const auto ext = cpu::cpuid(0x80000001).edx;
  if (!(ext & (1u << 26)))
    panic("CPU lacks 1 GiB pages");
  if (!(ext & (1u << 20)))
    panic("CPU lacks no-execute pages");
  // EFER.NXE before any table with an NX bit is loaded (the bit is reserved without it).
  constexpr std::uint32_t ia32_efer = 0xc0000080;
  cpu::wrmsr(ia32_efer, cpu::rdmsr(ia32_efer) | (1u << 11));
  for (std::uint64_t g = 0; g < 4; ++g)
    map_gib(g, g == device_gib);
  // Whole GiBs up to the end of RAM, at most max_mapped_ram (no wrap: a map may describe
  // RAM ending at 2^64).
  const std::uint64_t mapped_end = ram_end < max_mapped_ram ? ram_end : max_mapped_ram;
  const std::uint64_t gibs = (mapped_end >> 30) + ((mapped_end & ((1ull << 30) - 1)) != 0);
  for (std::uint64_t g = 4; g < gibs; ++g)
    map_gib(g, false);
  // The image: text read-execute, rodata read-only; data and bss keep read-write,
  // no-execute. The null page and the stack guard are not mapped at all.
  for (std::uint64_t a = image.text_start; a < image.rodata_start; a += 4096)
    entry_4k(a) = a | pte_present;
  for (std::uint64_t a = image.rodata_start; a < image.data_start; a += 4096)
    entry_4k(a) = a | pte_present | pte_nx;
  unmap_page(0);
  unmap_page(reinterpret_cast<std::uint64_t>(main_stack));
  asm volatile("mov %0, %%cr3" ::"r"(reinterpret_cast<std::uint64_t>(pml4)) : "memory");
  // CR0.WP: read-only pages are read-only for the kernel too.
  std::uint64_t cr0 = 0;
  asm volatile("mov %%cr0, %0" : "=r"(cr0));
  asm volatile("mov %0, %%cr0" ::"r"(cr0 | (1u << 16)) : "memory");
}

page_fault_kind classify_page_fault(std::uint64_t error, std::uint64_t cr2) noexcept {
  if (cr2 < 4096)
    return page_fault_kind::null;
  if (in_stack_guard(cr2))
    return page_fault_kind::stack_overflow;
  if (error & 16)
    return page_fault_kind::execute; // instruction fetch from a no-execute page
  if ((error & 1) && (error & 2))
    return page_fault_kind::write_read_only;
  return page_fault_kind::other;
}

// --- x2APIC -------------------------------------------------------------------------------------
namespace {
constexpr std::uint32_t ia32_apic_base = 0x1b, ia32_tsc_deadline = 0x6e0, x2apic_id = 0x802,
                        x2apic_tpr = 0x808, x2apic_svr = 0x80f, x2apic_lvt_timer = 0x832;
} // namespace

void enable_x2apic(core_block& b, std::uint32_t lvt_timer) noexcept {
  cpu::wrmsr(ia32_apic_base, cpu::rdmsr(ia32_apic_base) | (1u << 11) | (1u << 10));
  b.apic_id = static_cast<std::uint32_t>(cpu::rdmsr(x2apic_id));
  const bool ext_dest = (kvm_features() & (1u << 15)) != 0; // KVM_FEATURE_MSI_EXT_DEST_ID
  b.msi_address = msi_address(b.apic_id, ext_dest);
  if (b.msi_address == 0)
    panic("APIC id above 255 cannot be named in an MSI (no extended destination ids)");
  cpu::wrmsr(x2apic_tpr, 0);
  cpu::wrmsr(x2apic_svr, 0x100 | 0xff);
  cpu::wrmsr(x2apic_lvt_timer, lvt_timer);
}

void setup_local_apic(core_block& b) noexcept {
  const std::uint32_t features = cpu::cpuid(1).ecx;
  constexpr std::uint32_t needed = cpuid1_x2apic | cpuid1_tsc_deadline;
  if ((features & needed) != needed) {
    vtr_local_apic_fallback(b, features);
    return;
  }
  enable_x2apic(b, timer_vector | (2u << 17)); // TSC-deadline mode
}

[[noreturn]] void fatal_exception(const interrupt_frame& f, std::uint64_t cr2) noexcept {
  static const char* const names[32] = {"#DE", "#DB", "NMI", "#BP", "#OF", "#BR", "#UD", "#NM",
                                        "#DF", "?",   "#TS", "#NP", "#SS", "#GP", "#PF", "?",
                                        "#MF", "#AC", "#MC", "#XM", "#VE", "#CP"};
  console_try_again();
  const char* n = names[f.vector & 31] ? names[f.vector & 31] : "?";
  // An overflow faults on the guard (#PF), and pushing that fault's frame faults again:
  // #DF, on its own stack. Either way CR2 or the interrupted rsp is in the guard.
  const auto overflow = [] {
    const core_block* b = this_core_block();
    if (b->index == 0)
      print("\nvtr: stack overflow (main stack, %llu KiB)",
            static_cast<unsigned long long>(b->stack_bytes / 1024));
    else
      print("\nvtr: stack overflow (core %u stack, %llu KiB)", b->index,
            static_cast<unsigned long long>(b->stack_bytes / 1024));
  };
  if (f.vector == 8 && (in_stack_guard(cr2) || in_stack_guard(f.rsp)))
    overflow();
  if (f.vector == 14) {
    switch (classify_page_fault(f.error, cr2)) {
    case page_fault_kind::null:
      print("\nvtr: null pointer dereference");
      break;
    case page_fault_kind::stack_overflow:
      overflow();
      break;
    case page_fault_kind::execute:
      print("\nvtr: execution of a no-execute page (data, heap or stack)");
      break;
    case page_fault_kind::write_read_only:
      print("\nvtr: write to a read-only page (text or rodata)");
      break;
    case page_fault_kind::other:
      break;
    }
  }
  print("\nvtr exception %llu %s error=0x%llx rip=0x%llx rsp=0x%llx cr2=0x%llx\n",
        static_cast<unsigned long long>(f.vector), n, static_cast<unsigned long long>(f.error),
        static_cast<unsigned long long>(f.rip), static_cast<unsigned long long>(f.rsp),
        static_cast<unsigned long long>(cr2));
  panic("fatal CPU exception");
}

} // namespace vtr::x86_64::detail

namespace vtr::x86_64 {

// The default (local_apic.hpp): this HAL's only timer is the TSC-deadline one.
extern "C" [[gnu::weak]] void vtr_local_apic_fallback(detail::core_block&,
                                                      std::uint32_t cpuid1_ecx) noexcept {
  print("\nvtr: an image for Hyper-V needs the idle_source of hal/hyperv: no other can wake it\n");
  panic(cpuid1_ecx & cpuid1_x2apic ? "CPU lacks the TSC-deadline timer" : "CPU lacks x2APIC");
}

void setup_cpu(std::uint64_t ram_end, const image_layout& image) noexcept {
  auto& b = detail::boot_core;
  detail::load_gdt(detail::gdt);
  detail::enter_core_block(b); // after the GDT load, which clears GS
  b.stack_guard = reinterpret_cast<std::uint64_t>(detail::main_stack);
  b.stack_bytes = main_stack_bytes;
  detail::load_tss(detail::gdt, detail::tss, detail::ist_stacks);
  detail::load_idt();
  detail::setup_paging(ram_end, image);
  // Mask the legacy PICs (once, for the machine).
  cpu::outb(0x21, 0xff);
  cpu::outb(0xa1, 0xff);
  detail::setup_local_apic(b);
}

unsigned this_core() noexcept { return detail::this_core_block()->index; }
std::uint32_t this_apic_id() noexcept { return detail::this_core_block()->apic_id; }

std::uint64_t map_ram(std::uint64_t start, std::uint64_t pages) noexcept {
  constexpr std::uint64_t from = detail::device_gib << 30, to = (detail::device_gib + 1) << 30;
  constexpr std::uint64_t big_page = 2ull << 20;
  const std::uint64_t lo = std::max(start, from);
  const std::uint64_t hi = std::min(start + (pages << 12), to);
  std::uint64_t uncached = 0;
  if (lo >= hi)
    return uncached;
  VTR_ASSERT(!detail::other_cores_started);
  std::uint64_t* const pd =
      detail::split(detail::pdpt_for(detail::device_gib)[detail::device_gib], big_page);
  for (std::uint64_t a = lo; a < hi;) {
    std::uint64_t& big = pd[(a >> 21) & 511];
    const std::uint64_t next = std::min((a | (big_page - 1)) + 1, hi);
    if ((big & detail::pte_huge) && next - a == big_page) {
      big &= ~detail::pte_uncached;
      detail::forget_translation(a);
    } else if (!(big & detail::pte_huge) || detail::tables_used < detail::table_pool_size / 2) {
      // Part of a big page: the rest of it may be a device's.
      std::uint64_t* const pt = detail::split(big, 4096);
      for (std::uint64_t page = a; page < next; page += 4096) {
        pt[(page >> 12) & 511] &= ~detail::pte_uncached;
        detail::forget_translation(page);
      }
    } else {
      uncached += (next - a) >> 12;
    }
    a = next;
  }
  return uncached;
}

// Firmware runtime services stay callable (ResetSystem on hardware without the QEMU exit
// port): their code pages may execute. Read-write, as the firmware expects of them.
bool map_firmware(std::uint64_t start, std::uint64_t pages) noexcept {
  constexpr std::uint64_t limit = 256ull << 39;
  if (pages == 0)
    return true;
  if (pages > (limit >> 12) || start > limit - (pages << 12))
    return false;
  const std::uint64_t end = start + (pages << 12);
  unsigned need = 0; // PDPTs for 512 GiB areas not mapped yet
  for (std::uint64_t i4 = start >> 39; i4 <= (end - 1) >> 39; ++i4)
    need += (detail::pml4[i4] & detail::pte_present) ? 0 : 1;
  if (need > detail::table_pool_size - detail::tables_used)
    return false;
  for (std::uint64_t g = start >> 30; g <= (end - 1) >> 30; ++g)
    detail::map_gib(g, false); // leaves a mapped GiB (RAM, an uncached MMIO one) as it is
  return true;
}

void allow_execute(std::uint64_t start, std::uint64_t pages) noexcept {
  VTR_ASSERT(!detail::other_cores_started);
  for (std::uint64_t i = 0; i < pages; ++i) {
    const std::uint64_t a = start + (i << 12);
    detail::entry_4k(a) &= ~detail::pte_nx;
    detail::forget_translation(a);
  }
}

std::uint64_t main_stack_top() noexcept {
  return reinterpret_cast<std::uint64_t>(detail::main_stack + sizeof detail::main_stack);
}

time::instant tsc_clock::now() const noexcept {
  return time::instant{static_cast<std::int64_t>(tsc_to_ns(cpu::rdtsc()))};
}
std::uint64_t tsc_hz() noexcept { return detail::tsc_frequency; }
void set_tsc_frequency(std::uint64_t hz) noexcept {
  detail::tsc_frequency = hz;
  detail::scale = tsc_scale::from_hz(hz);
}
std::uint64_t tsc_to_ns(std::uint64_t ticks) noexcept { return detail::scale.to_ns(ticks); }

std::uint64_t reported_tsc_hz() noexcept {
  const auto l15 = cpu::cpuid(0, 0).eax >= 0x15 ? cpu::cpuid(0x15) : cpu::cpuid_result{};
  if (l15.eax && l15.ebx && l15.ecx)
    return static_cast<std::uint64_t>(l15.ecx) * l15.ebx / l15.eax;
  if (const std::uint64_t hz = detail::kvmclock_tsc_hz())
    return hz;
  return detail::hyperv_tsc_hz();
}

// Out of line: a boot calls it twice, and the search is most of it.
[[gnu::noinline]] std::uint32_t kvm_features() noexcept {
  const auto leaves =
      find_hypervisor_leaves([](std::uint32_t leaf) { return cpu::cpuid(leaf); }, kvm_signature);
  return leaves ? cpu::cpuid(leaves + 1).eax : 0;
}

interrupt_counts interrupts_taken() noexcept {
  const auto* b = detail::this_core_block();
  return {b->timer_interrupts, b->device_interrupts};
}

void set_interrupt_sink(exec::interrupt_source* sink) noexcept {
  static_assert(sizeof(std::atomic<std::uint64_t>) == sizeof(std::uint64_t));
  auto* b = detail::this_core_block();
  b->sink = sink;
  b->pending_word = sink ? reinterpret_cast<std::uint64_t*>(&sink->pending_word()) : nullptr;
}
exec::interrupt_source* interrupt_sink() noexcept {
  return static_cast<exec::interrupt_source*>(detail::this_core_block()->sink);
}

msi_message msi_for_line(unsigned line) noexcept {
  VTR_ASSERT(line < exec::interrupt_source::max_lines);
  return {dma_addr{detail::this_core_block()->msi_address}, msi_vector_base + line};
}

// Weak, with interrupt_apic: src/xapic.cpp replaces both in an image that links it.
[[gnu::weak]] void self_interrupt(unsigned line) noexcept {
  VTR_ASSERT(line < exec::interrupt_source::max_lines);
  cpu::wrmsr(0x83f, msi_vector_base + line); // x2APIC SELF IPI register
}
[[gnu::weak]] void interrupt_apic(std::uint32_t apic_id, unsigned line) noexcept {
  VTR_ASSERT(line < exec::interrupt_source::max_lines);
  // A write to the x2APIC ICR is not serializing: what the receiver is to find (a message
  // in a ring) must be visible before the interrupt can arrive.
  asm volatile("mfence; lfence" ::: "memory");
  // Fixed delivery, physical destination, edge: the line's vector on that core.
  cpu::wrmsr(0x830, (std::uint64_t{apic_id} << 32) | (msi_vector_base + line));
}

// The TSC-deadline timer is one-shot. If it fires before the cli, the check after the cli
// must see that, or the hlt below sleeps until some other interrupt (a soak run once idled
// 100 s past a 20 ms timer this way). So the check compares the TSC with the tick the
// register holds, which the timer's handler replaces with 0, and the tick asked for is the
// first whose time in ns is at or past the deadline (tsc_scale::deadline_tick). The
// register may hold an earlier one (deadline.hpp): the wait then ends early, never late.
void idle_source::wait(time::instant deadline) noexcept {
  auto* const core = detail::this_core_block();
  const bool timed = deadline != time::instant::max();
  if (timed) {
    const auto ns = deadline.ns <= 0 ? 0 : static_cast<std::uint64_t>(deadline.ns);
    const std::uint64_t target = detail::scale.deadline_tick(ns);
    const std::uint64_t now = cpu::rdtsc();
    arm_by(core->timer_armed, target > now ? target : now + 1, now,
           [](std::uint64_t tick) { cpu::wrmsr(detail::ia32_tsc_deadline, tick); });
  }
  cpu::cli();
  if (timed && shot_spent(core->timer_armed, cpu::rdtsc())) {
    cpu::sti();
    return;
  }
  if (auto* sink = static_cast<exec::interrupt_source*>(core->sink); sink && sink->pending()) {
    cpu::sti();
    return;
  }
  cpu::sti_hlt();
}

volatile void* map_mmio(phys_addr at, std::uint64_t size) noexcept {
  const std::uint64_t phys = at.value;
  // nullptr (machine::mmio_mapper), with nothing changed, for an empty range, one that
  // wraps, one past what the identity map covers (256 PML4 entries: 128 TiB), or one
  // whose page tables the pool cannot hold.
  constexpr std::uint64_t limit = 256ull << 39;
  const std::uint64_t end = phys + size;
  if (size == 0 || end < phys || end > limit)
    return nullptr;
  // Tables this may take at most: a PDPT per 512 GiB not yet mapped, and for each GiB
  // already mapped write-back, a page directory and a page table for each of the (at most
  // two) 2 MiB pages the range covers only in part: a 2 MiB page it covers whole becomes
  // uncached as it is (so a 256 MiB ECAM window takes one table, not 130). A GiB or a 2 MiB
  // page that is uncached already, or a GiB not mapped, takes none.
  std::uint64_t worst = 0;
  const auto for_part = [](std::uint64_t gib_entry, std::uint64_t a) -> std::uint64_t {
    if ((a & 0x1fffff) == 0)
      return 0;
    if (gib_entry & detail::pte_huge)
      return 1;
    const std::uint64_t big = detail::split(gib_entry, 2ull << 20)[(a >> 21) & 511];
    return (big & detail::pte_huge) && !(big & detail::pte_pcd) ? 1 : 0;
  };
  for (std::uint64_t i4 = phys >> 39; i4 <= (end - 1) >> 39; ++i4)
    worst += (detail::pml4[i4] & detail::pte_present) ? 0 : 1;
  for (std::uint64_t g = phys >> 30; g <= (end - 1) >> 30 && worst <= detail::table_pool_size;
       ++g) {
    if (!(detail::pml4[g >> 9] & detail::pte_present))
      continue;
    const std::uint64_t e = detail::pdpt_for(g)[g & 511];
    if (!(e & detail::pte_present) || ((e & detail::pte_huge) && (e & detail::pte_pcd)))
      continue;
    const std::uint64_t lo = std::max(phys, g << 30), hi = std::min(end, (g + 1) << 30);
    worst += ((e & detail::pte_huge) ? 1 : 0) + for_part(e, lo) + for_part(e, hi);
  }
  if (worst > detail::table_pool_size - detail::tables_used)
    return nullptr;
  for (std::uint64_t g = phys >> 30; g <= (end - 1) >> 30; ++g) {
    std::uint64_t& e = detail::pdpt_for(g)[g & 511];
    if (!(e & detail::pte_present)) {
      detail::map_gib(g, true);
      continue;
    }
    if ((e & detail::pte_huge) && (e & detail::pte_pcd))
      continue; // the whole GiB is uncached already
    // Mapped write-back (RAM or a low GiB): only the range's own pages become uncached.
    // Leaving them write-back relied on the firmware's MTRRs to make MMIO uncached.
    const std::uint64_t lo = std::max(phys, g << 30) & ~0xfffull;
    const std::uint64_t hi = std::min(end, (g + 1) << 30);
    std::uint64_t* pd = detail::split(e, 2ull << 20);
    for (std::uint64_t a = lo; a < hi;) {
      std::uint64_t& big = pd[(a >> 21) & 511];
      if ((big & detail::pte_huge) && (big & detail::pte_pcd)) {
        a = (a | 0x1fffff) + 1; // uncached already, as devices beside RAM are (map_ram)
        continue;
      }
      if (!(big & detail::pte_huge)) {
        const std::uint64_t page = detail::split(big, 4096)[(a >> 12) & 511];
        if ((page & detail::pte_present) && (page & detail::pte_pcd)) {
          a += 4096; // the same, in a 2 MiB page that holds the end of the RAM
          continue;
        }
      }
      // Changes present pages: only while no other core runs (no TLB shootdown).
      VTR_ASSERT(!detail::other_cores_started);
      if ((a & 0x1fffff) == 0 && hi - a >= (2ull << 20) && (big & detail::pte_huge)) {
        big |= detail::pte_pcd | detail::pte_pwt; // a whole 2 MiB page: no table
        detail::forget_translation(a);
        a += 2ull << 20;
        continue;
      }
      std::uint64_t& p = detail::entry_4k(a);
      if (!(p & detail::pte_present))
        p = a | detail::pte_present | detail::pte_write | detail::pte_nx;
      p |= detail::pte_pcd | detail::pte_pwt;
      detail::forget_translation(a);
      a += 4096;
    }
  }
  return reinterpret_cast<volatile void*>(phys);
}

bool page_uncached(std::uint64_t addr) noexcept {
  const std::uint64_t e4 = detail::pml4[(addr >> 39) & 511];
  if (!(e4 & detail::pte_present))
    return false;
  const auto* pdpt = reinterpret_cast<const std::uint64_t*>(e4 & ~0xfffull & ((1ull << 52) - 1));
  const std::uint64_t e3 = pdpt[(addr >> 30) & 511];
  if (!(e3 & detail::pte_present))
    return false;
  if (e3 & detail::pte_huge)
    return (e3 & detail::pte_pcd) != 0;
  const auto* pd = reinterpret_cast<const std::uint64_t*>(e3 & ~0xfffull & ((1ull << 52) - 1));
  const std::uint64_t e2 = pd[(addr >> 21) & 511];
  if (!(e2 & detail::pte_present))
    return false;
  if (e2 & detail::pte_huge)
    return (e2 & detail::pte_pcd) != 0;
  const auto* pt = reinterpret_cast<const std::uint64_t*>(e2 & ~0xfffull & ((1ull << 52) - 1));
  const std::uint64_t e1 = pt[(addr >> 12) & 511];
  return (e1 & detail::pte_present) && (e1 & detail::pte_pcd);
}

volatile void* map_write_combining(phys_addr at, std::uint64_t size) noexcept {
  const std::uint64_t phys = at.value;
  constexpr std::uint64_t limit = 256ull << 39;
  const std::uint64_t end = phys + size;
  if (size == 0 || end < phys || end > limit)
    return nullptr;
  // Tables this may take at most: a PDPT per 512 GiB not yet mapped, and per GiB a page
  // directory (every GiB is split into 2 MiB pages) and a page table for each of the (at
  // most two) 2 MiB pages the range covers only in part.
  std::uint64_t worst = 0;
  for (std::uint64_t i4 = phys >> 39; i4 <= (end - 1) >> 39; ++i4)
    worst += (detail::pml4[i4] & detail::pte_present) ? 0 : 1;
  for (std::uint64_t g = phys >> 30; g <= (end - 1) >> 30 && worst <= detail::table_pool_size;
       ++g) {
    const std::uint64_t lo = std::max(phys, g << 30), hi = std::min(end, (g + 1) << 30);
    worst += 1 + ((lo & 0x1fffff) != 0 ? 1 : 0) + ((hi & 0x1fffff) != 0 ? 1 : 0);
  }
  if (worst > detail::table_pool_size - detail::tables_used)
    return nullptr;
  // Changes present pages and this core's PAT: only while no other core runs (a started
  // core copies the boot core's PAT; there is no TLB shootdown).
  VTR_ASSERT(!detail::other_cores_started);
  // PAT entry 4 (PAT set, PCD and PWT clear) to write-combining (type 1). The power-on
  // value there is write-back, which no mapping here selects, so no live mapping changes
  // type.
  constexpr std::uint32_t ia32_pat = 0x277;
  const std::uint64_t pat = cpu::rdmsr(ia32_pat);
  cpu::wrmsr(ia32_pat, (pat & ~(0xffull << 32)) | (0x01ull << 32));
  for (std::uint64_t g = phys >> 30; g <= (end - 1) >> 30; ++g) {
    std::uint64_t& e = detail::pdpt_for(g)[g & 511];
    if (!(e & detail::pte_present))
      detail::map_gib(g, false);
    const std::uint64_t lo = std::max(phys, g << 30) & ~0xfffull;
    const std::uint64_t hi = std::min(end, (g + 1) << 30);
    std::uint64_t* pd = detail::split(e, 2ull << 20);
    for (std::uint64_t a = lo; a < hi;) {
      std::uint64_t& big = pd[(a >> 21) & 511];
      if ((a & 0x1fffff) == 0 && hi - a >= (2ull << 20) && (big & detail::pte_huge)) {
        big = (big & ~(detail::pte_pcd | detail::pte_pwt)) | detail::pte_pat_huge;
        detail::forget_translation(a);
        a += 2ull << 20;
        continue;
      }
      std::uint64_t& p = detail::entry_4k(a);
      if (!(p & detail::pte_present))
        p = a | detail::pte_present | detail::pte_write | detail::pte_nx;
      p = (p & ~(detail::pte_pcd | detail::pte_pwt)) | detail::pte_pat_4k;
      detail::forget_translation(a);
      a += 4096;
    }
  }
  // The caches hold no line of the range as another type: it was write-back only where
  // the MTRRs make it uncached, which caches nothing.
  return reinterpret_cast<volatile void*>(phys);
}

bool page_write_combining(std::uint64_t addr) noexcept {
  const std::uint64_t e4 = detail::pml4[(addr >> 39) & 511];
  if (!(e4 & detail::pte_present))
    return false;
  const auto* pdpt = reinterpret_cast<const std::uint64_t*>(e4 & ~0xfffull & ((1ull << 52) - 1));
  const std::uint64_t e3 = pdpt[(addr >> 30) & 511];
  if (!(e3 & detail::pte_present) || (e3 & detail::pte_huge))
    return false;
  const auto* pd = reinterpret_cast<const std::uint64_t*>(e3 & ~0xfffull & ((1ull << 52) - 1));
  const std::uint64_t e2 = pd[(addr >> 21) & 511];
  const std::uint64_t pat_index = 4;
  const auto type = [](std::uint64_t entry, std::uint64_t pat_bit) {
    return ((entry & pat_bit) ? 4u : 0u) | ((entry & detail::pte_pcd) ? 2u : 0u) |
           ((entry & detail::pte_pwt) ? 1u : 0u);
  };
  if (!(e2 & detail::pte_present))
    return false;
  if (e2 & detail::pte_huge)
    return type(e2, detail::pte_pat_huge) == pat_index && ((cpu::rdmsr(0x277) >> 32) & 0x7) == 1;
  const auto* pt = reinterpret_cast<const std::uint64_t*>(e2 & ~0xfffull & ((1ull << 52) - 1));
  const std::uint64_t e1 = pt[(addr >> 12) & 511];
  return (e1 & detail::pte_present) && type(e1, detail::pte_pat_4k) == pat_index &&
         ((cpu::rdmsr(0x277) >> 32) & 0x7) == 1;
}

std::uint32_t port_config_access::read32(pci::address a, std::uint16_t off) noexcept {
  if (off >= 256 || a.device >= 32 || a.function >= 8) // not reachable: would alias another
    return 0xffffffffu;
  cpu::outl(0xcf8, 0x80000000u | (std::uint32_t{a.bus} << 16) | (std::uint32_t{a.device} << 11) |
                       (std::uint32_t{a.function} << 8) | (off & 0xfc));
  return cpu::inl(0xcfc);
}
void port_config_access::write32(pci::address a, std::uint16_t off, std::uint32_t v) noexcept {
  if (off >= 256 || a.device >= 32 || a.function >= 8)
    return;
  cpu::outl(0xcf8, 0x80000000u | (std::uint32_t{a.bus} << 16) | (std::uint32_t{a.device} << 11) |
                       (std::uint32_t{a.function} << 8) | (off & 0xfc));
  cpu::outl(0xcfc, v);
}

} // namespace vtr::x86_64
