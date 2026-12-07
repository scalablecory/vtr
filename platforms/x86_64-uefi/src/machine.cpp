// CPU and machine setup after ExitBootServices: GDT, IDT, identity paging, x2APIC with the
// TSC-deadline timer, the TSC clock and the idle source.
#include <vtr/platform/cpu.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/platform/tsc_math.hpp>

extern "C" char vtr_isr_stubs[];

namespace vtr::platform::detail {

struct interrupt_frame {
  std::uint64_t r15, r14, r13, r12, r11, r10, r9, r8, rbp, rdi, rsi, rdx, rcx, rbx, rax;
  std::uint64_t vector, error;
  std::uint64_t rip, cs, rflags, rsp, ss;
};
exec::interrupt_source* irq_sink = nullptr;
extern std::uint64_t* irq_pending_word;

// --- clock ----------------------------------------------------------------------------------
std::uint64_t tsc_frequency = 0;
tsc_scale scale;
void set_tsc_frequency(std::uint64_t hz) noexcept {
  tsc_frequency = hz;
  scale = tsc_scale::from_hz(hz);
}
std::uint64_t tsc_to_ns(std::uint64_t t) noexcept { return scale.to_ns(t); }

// --- GDT and IDT ------------------------------------------------------------------------------
namespace {
struct [[gnu::packed]] descriptor_pointer {
  std::uint16_t limit;
  std::uint64_t base;
};
alignas(16) std::uint64_t gdt[3] = {
    0,
    0x00af9a000000ffffull, // 0x08: 64-bit code, DPL 0
    0x00cf92000000ffffull, // 0x10: data
};
struct idt_gate {
  std::uint16_t offset0, selector;
  std::uint8_t ist, type;
  std::uint16_t offset1;
  std::uint32_t offset2, reserved;
};
static_assert(sizeof(idt_gate) == 16);
alignas(16) idt_gate idt[256];

void load_gdt() noexcept {
  descriptor_pointer p{sizeof gdt - 1, reinterpret_cast<std::uint64_t>(gdt)};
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

void load_idt() noexcept {
  for (unsigned v = 0; v < 256; ++v) {
    auto a = reinterpret_cast<std::uint64_t>(vtr_isr_stubs + 16 * v);
    idt[v] = {
        static_cast<std::uint16_t>(a),       0x08, 0, 0x8e, static_cast<std::uint16_t>(a >> 16),
        static_cast<std::uint32_t>(a >> 32), 0};
  }
  descriptor_pointer p{sizeof idt - 1, reinterpret_cast<std::uint64_t>(idt)};
  asm volatile("lidt %0" ::"m"(p) : "memory");
}

// --- paging ------------------------------------------------------------------------------------
// Identity map with 1 GiB pages. Low 4 GiB at boot (the top GiB uncached: MMIO on q35),
// plus all RAM; map_mmio adds uncached GiB pages on demand.
constexpr std::uint64_t pte_present = 1, pte_write = 2, pte_pwt = 8, pte_pcd = 16, pte_huge = 128;
constexpr unsigned table_pool_size = 32;
alignas(4096) std::uint64_t pml4[512];
alignas(4096) std::uint64_t table_pool[table_pool_size][512];
unsigned tables_used = 0;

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
  e = (gib << 30) | pte_present | pte_write | pte_huge | (uncached ? pte_pcd | pte_pwt : 0);
  asm volatile("invlpg (%0)" ::"r"(gib << 30) : "memory");
}
} // namespace

void setup_paging(std::uint64_t ram_end) noexcept {
  if (!(cpu::cpuid(0x80000001).edx & (1u << 26)))
    panic("CPU lacks 1 GiB pages");
  for (std::uint64_t g = 0; g < 4; ++g)
    map_gib(g, g == 3);
  for (std::uint64_t g = 4; g < (ram_end + (1ull << 30) - 1) >> 30; ++g)
    map_gib(g, false);
  asm volatile("mov %0, %%cr3" ::"r"(reinterpret_cast<std::uint64_t>(pml4)) : "memory");
}

// --- x2APIC -------------------------------------------------------------------------------------
namespace {
constexpr std::uint32_t ia32_apic_base = 0x1b, ia32_tsc_deadline = 0x6e0, x2apic_id = 0x802,
                        x2apic_tpr = 0x808, x2apic_svr = 0x80f, x2apic_lvt_timer = 0x832;
std::uint32_t apic_id = 0;
} // namespace

void setup_apic() noexcept {
  auto f1 = cpu::cpuid(1);
  if (!(f1.ecx & (1u << 21)))
    panic("CPU lacks x2APIC");
  if (!(f1.ecx & (1u << 24)))
    panic("CPU lacks the TSC-deadline timer");
  // Mask the legacy PICs.
  cpu::outb(0x21, 0xff);
  cpu::outb(0xa1, 0xff);
  cpu::wrmsr(ia32_apic_base, cpu::rdmsr(ia32_apic_base) | (1u << 11) | (1u << 10));
  apic_id = static_cast<std::uint32_t>(cpu::rdmsr(x2apic_id));
  cpu::wrmsr(x2apic_tpr, 0);
  cpu::wrmsr(x2apic_svr, 0x100 | 0xff);
  cpu::wrmsr(x2apic_lvt_timer, timer_vector | (2u << 17)); // TSC-deadline mode
}

void setup_cpu(std::uint64_t ram_end) noexcept {
  load_gdt();
  load_idt();
  setup_paging(ram_end);
  setup_apic();
}

[[noreturn]] void fatal_exception(const interrupt_frame& f, std::uint64_t cr2) noexcept {
  static const char* const names[32] = {"#DE", "#DB", "NMI", "#BP", "#OF", "#BR", "#UD", "#NM",
                                        "#DF", "?",   "#TS", "#NP", "#SS", "#GP", "#PF", "?",
                                        "#MF", "#AC", "#MC", "#XM", "#VE", "#CP"};
  const char* n = names[f.vector & 31] ? names[f.vector & 31] : "?";
  print("\nvtr exception %llu %s error=0x%llx rip=0x%llx rsp=0x%llx cr2=0x%llx\n",
        static_cast<unsigned long long>(f.vector), n, static_cast<unsigned long long>(f.error),
        static_cast<unsigned long long>(f.rip), static_cast<unsigned long long>(f.rsp),
        static_cast<unsigned long long>(cr2));
  finish(1);
}

} // namespace vtr::platform::detail

namespace vtr::platform {

time::instant tsc_clock::now() const noexcept {
  return time::instant{static_cast<std::int64_t>(detail::tsc_to_ns(cpu::rdtsc()))};
}
std::uint64_t tsc_hz() noexcept { return detail::tsc_frequency; }

void set_interrupt_sink(exec::interrupt_source* sink) noexcept {
  static_assert(sizeof(std::atomic<std::uint64_t>) == sizeof(std::uint64_t));
  detail::irq_sink = sink;
  detail::irq_pending_word =
      sink ? reinterpret_cast<std::uint64_t*>(&sink->pending_word()) : nullptr;
}

msi_message msi_for_line(unsigned line) noexcept {
  VTR_ASSERT(line < exec::interrupt_source::max_lines);
  return {0xfee00000ull | (std::uint64_t{detail::apic_id & 0xff} << 12), msi_vector_base + line};
}

void self_interrupt(unsigned line) noexcept {
  VTR_ASSERT(line < exec::interrupt_source::max_lines);
  cpu::wrmsr(0x83f, msi_vector_base + line); // x2APIC SELF IPI register
}

// The TSC-deadline timer is one-shot. If it fires between the wrmsr and the cli, the
// check after the cli must see that, or the hlt below sleeps until some other interrupt
// (a soak run once idled 100 s past a 20 ms timer this way). So the check compares the
// TSC with the value programmed, and the value is the first tick whose time in ns is at
// or past the deadline (tsc_scale::deadline_tick).
void idle_source::wait(time::instant deadline) noexcept {
  std::uint64_t armed = ~std::uint64_t{0};
  if (deadline != time::instant::max()) {
    const auto ns = deadline.ns <= 0 ? 0 : static_cast<std::uint64_t>(deadline.ns);
    const std::uint64_t target = detail::scale.deadline_tick(ns);
    const std::uint64_t now = cpu::rdtsc();
    armed = target > now ? target : now + 1;
    cpu::wrmsr(detail::ia32_tsc_deadline, armed);
  }
  cpu::cli();
  if (cpu::rdtsc() >= armed) {
    cpu::sti();
    return;
  }
  if (detail::irq_sink && detail::irq_sink->pending()) {
    cpu::sti();
    return;
  }
  cpu::sti_hlt();
}

volatile void* map_mmio(std::uint64_t phys, std::uint64_t size) noexcept {
  for (std::uint64_t g = phys >> 30; g <= (phys + size - 1) >> 30; ++g)
    detail::map_gib(g, true);
  return reinterpret_cast<volatile void*>(phys);
}

std::uint32_t port_config_access::read32(pci::address a, std::uint16_t off) noexcept {
  cpu::outl(0xcf8, 0x80000000u | (std::uint32_t{a.bus} << 16) | (std::uint32_t{a.device} << 11) |
                       (std::uint32_t{a.function} << 8) | (off & 0xfc));
  return cpu::inl(0xcfc);
}
void port_config_access::write32(pci::address a, std::uint16_t off, std::uint32_t v) noexcept {
  cpu::outl(0xcf8, 0x80000000u | (std::uint32_t{a.bus} << 16) | (std::uint32_t{a.device} << 11) |
                       (std::uint32_t{a.function} << 8) | (off & 0xfc));
  cpu::outl(0xcfc, v);
}

} // namespace vtr::platform
