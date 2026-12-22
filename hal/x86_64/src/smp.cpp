// Starting the other cores (decision 0037): INIT-SIPI-SIPI through a real-mode trampoline,
// which takes each core from real mode through 32-bit protected mode to long mode on the
// boot core's page tables, then to vtr_ap_main on the core's own stack. In its own file so
// an image that never calls start_cores links none of it.
//
// The firmware's MP services are not used: at ExitBootServices EDK2 leaves the cores it
// started running its own code, so the image starts them from reset itself.
#include "core_setup.hpp"
#include <atomic>
#include <cstring>
#include <new>
#include <vtr/x86_64/x86_64.hpp>

// The trampoline, copied to a page below 1 MiB (SIPI starts a core in real mode at
// vector:0000, the vector being the page number). %esi holds the page's address from the
// first instructions on; the fields at the end are filled in by start_cores.
asm(R"(
  .pushsection .text.vtr_ap_trampoline,"ax",@progbits
  .balign 16
  .globl vtr_ap_trampoline, vtr_ap_trampoline_end, vtr_ap_gdtr, vtr_ap_pm32_ptr
  .globl vtr_ap_lm64_ptr, vtr_ap_params, vtr_ap_pm32, vtr_ap_lm64
  .hidden vtr_ap_trampoline, vtr_ap_trampoline_end, vtr_ap_gdtr, vtr_ap_pm32_ptr
  .hidden vtr_ap_lm64_ptr, vtr_ap_params, vtr_ap_pm32, vtr_ap_lm64
vtr_ap_trampoline:
  .code16
  cli
  cld
  movw %cs, %ax
  movw %ax, %ds
  movzwl %ax, %esi
  shll $4, %esi
  lgdtl vtr_ap_gdtr - vtr_ap_trampoline
  movl %cr0, %eax
  orl $1, %eax
  movl %eax, %cr0
  ljmpl *(vtr_ap_pm32_ptr - vtr_ap_trampoline)
  .code32
vtr_ap_pm32:
  movw $0x10, %ax
  movw %ax, %ds
  movw %ax, %es
  movw %ax, %ss
  movl %cr4, %eax
  orl $0x20, %eax
  movl %eax, %cr4
  movl (vtr_ap_params - vtr_ap_trampoline)(%esi), %eax
  movl %eax, %cr3
  movl $0xc0000080, %ecx
  rdmsr
  orl $0x900, %eax
  wrmsr
  movl %cr0, %eax
  orl $0x80000001, %eax
  movl %eax, %cr0
  ljmpl *(vtr_ap_lm64_ptr - vtr_ap_trampoline)(%esi)
  .code64
vtr_ap_lm64:
  movl %esi, %esi
  movq (vtr_ap_params - vtr_ap_trampoline + 8)(%rsi), %rax
  movq %rax, %cr0
  movq (vtr_ap_params - vtr_ap_trampoline + 16)(%rsi), %rax
  movq %rax, %cr4
  movq (vtr_ap_params - vtr_ap_trampoline + 24)(%rsi), %rax
  testq %rax, %rax
  jz 1f
  movq %rax, %rdx
  shrq $32, %rdx
  xorl %ecx, %ecx
  xsetbv
1:
  fninit
  movq (vtr_ap_params - vtr_ap_trampoline + 32)(%rsi), %rsp
  movq (vtr_ap_params - vtr_ap_trampoline + 48)(%rsi), %rdi
  callq *(vtr_ap_params - vtr_ap_trampoline + 40)(%rsi)
  ud2
  .balign 8
vtr_ap_gdt:
  .quad 0, 0x00af9a000000ffff, 0x00cf92000000ffff, 0x00cf9a000000ffff
vtr_ap_gdtr:
  .word 31
  .long 0
vtr_ap_pm32_ptr:
  .long 0
  .word 0x18
vtr_ap_lm64_ptr:
  .long 0
  .word 0x08
  .balign 8
vtr_ap_params:
  .space 56
vtr_ap_trampoline_end:
  .popsection
)");

extern "C" {
extern const char vtr_ap_trampoline[], vtr_ap_trampoline_end[], vtr_ap_gdtr[], vtr_ap_pm32_ptr[],
    vtr_ap_lm64_ptr[], vtr_ap_params[], vtr_ap_pm32[], vtr_ap_lm64[];
}

namespace vtr::x86_64::detail {
namespace {

// What the trampoline reads (vtr_ap_params; the offsets are in its assembly).
struct trampoline_params {
  std::uint64_t cr3, cr0, cr4, xcr0, stack, entry, arg;
};
static_assert(sizeof(trampoline_params) == 56);

// The last page of a started core's memory.
struct ap_state {
  core_block block;
  alignas(16) gdt_table gdt;
  alignas(16) task_state tss;
  ist_stack* ist;
  core_entry entry;
  void* arg;
  std::uint64_t pat;
  std::uint64_t trampoline;
  // The start handshake, this core's own (M3 review M3A-4: one shared "last answered"
  // index let a core that answered late be taken for the next one). The core moves it
  // from waiting to answered and waits for go; the boot core moves waiting to abandoned
  // when it gives up, or answered to go. Exactly one of the two moves from waiting wins.
  std::atomic<std::uint32_t> start{0};
};
enum : std::uint32_t { start_waiting = 0, start_answered = 1, start_go = 2, start_abandoned = 3 };
constexpr std::size_t stack_offset = 4096, ist_offset = stack_offset + main_stack_bytes,
                      state_offset = ist_offset + 3 * ist_bytes;
static_assert(sizeof(ap_state) <= 4096 && state_offset + 4096 == core_memory_bytes);

constexpr std::uint32_t ia32_pat = 0x277, x2apic_icr = 0x830;

void delay_us(std::uint64_t us) noexcept {
  const auto until = tsc_clock{}.now().ns + static_cast<std::int64_t>(us * 1000);
  while (tsc_clock{}.now().ns < until)
    cpu::pause();
}

// Waits up to `us` microseconds for the core of `s` to answer.
bool await_answer(const ap_state& s, std::uint64_t us) noexcept {
  const auto until = tsc_clock{}.now().ns + static_cast<std::int64_t>(us * 1000);
  do {
    if (s.start.load(std::memory_order_acquire) == start_answered)
      return true;
    cpu::pause();
  } while (tsc_clock{}.now().ns < until);
  return s.start.load(std::memory_order_acquire) == start_answered;
}

// After the waits: the core runs (go) if it answered, else it is abandoned before it can,
// so a late answer finds it abandoned and halts. True if the core runs.
bool decide(ap_state& s) noexcept {
  std::uint32_t expected = start_waiting;
  if (s.start.compare_exchange_strong(expected, start_abandoned, std::memory_order_acq_rel))
    return false;
  s.start.store(start_go, std::memory_order_release); // it answered (now or before)
  return true;
}

std::uint64_t read_cr(int n) noexcept {
  std::uint64_t v = 0;
  if (n == 0)
    asm volatile("mov %%cr0, %0" : "=r"(v));
  else if (n == 3)
    asm volatile("mov %%cr3, %0" : "=r"(v));
  else
    asm volatile("mov %%cr4, %0" : "=r"(v));
  return v;
}

} // namespace

[[gnu::weak]] void send_ipi(std::uint32_t apic_id, std::uint32_t command) noexcept {
  // A write to the x2APIC ICR is not serializing: the trampoline and its parameters must
  // be visible before the core can run.
  asm volatile("mfence; lfence" ::: "memory");
  cpu::wrmsr(x2apic_icr, (std::uint64_t{apic_id} << 32) | command);
}

// The first C++ a started core runs, on its own stack, interrupts disabled.
extern "C" [[noreturn]] void vtr_ap_main(ap_state* s) noexcept {
  load_gdt(s->gdt);
  enter_core_block(s->block); // after the GDT load, which clears GS
  load_tss(s->gdt, s->tss, s->ist);
  load_idt_shared();
  cpu::wrmsr(ia32_pat, s->pat);
  setup_local_apic(s->block);
  // The boot core makes the trampoline page no-execute again after the last start: drop
  // this core's translation of it, so that change needs no shootdown.
  asm volatile("invlpg (%0)" ::"r"(s->trampoline) : "memory");
  std::uint32_t expected = start_waiting;
  if (!s->start.compare_exchange_strong(expected, start_answered, std::memory_order_acq_rel)) {
    for (;;) // abandoned: the boot core gave up on this core and is sending INIT
      asm volatile("cli; hlt");
  }
  while (s->start.load(std::memory_order_acquire) != start_go)
    cpu::pause();
  cpu::sti();
  s->entry(s->block.index, s->arg);
  cpu::cli();
  for (;;)
    asm volatile("hlt");
}

} // namespace vtr::x86_64::detail

namespace vtr::x86_64 {

unsigned start_cores(std::uint64_t trampoline, core_spec* cores, unsigned count, core_entry entry,
                     void* arg) noexcept {
  using namespace detail;
  VTR_ASSERT(this_core() == 0 && !other_cores_started);
  const auto bytes = static_cast<std::size_t>(vtr_ap_trampoline_end - vtr_ap_trampoline);
  if (count == 0 || trampoline < 0x1000 || trampoline >= 0x100000 || (trampoline & 0xfff) ||
      bytes > 4096)
    return 0;
  const std::uint64_t cr3 = read_cr(3);
  if (cr3 >> 32)
    panic("page tables above 4 GiB: the core-start trampoline cannot load them");
#if VTR_MAX_CORES > 1
  share_console(); // before any other core can print
#endif

  // Every page-table change before the first core runs: the guard pages, and the
  // trampoline's page made executable.
  for (unsigned i = 0; i < count; ++i) {
    VTR_ASSERT(cores[i].memory && !(reinterpret_cast<std::uintptr_t>(cores[i].memory) & 0xfff));
    unmap_page(reinterpret_cast<std::uint64_t>(cores[i].memory));
  }
  std::uint64_t& tramp_pte = entry_4k(trampoline);
  const std::uint64_t tramp_saved = tramp_pte;
  tramp_pte &= ~(std::uint64_t{1} << 63);
  asm volatile("invlpg (%0)" ::"r"(trampoline) : "memory");

  auto* page = reinterpret_cast<char*>(trampoline);
  std::memcpy(page, vtr_ap_trampoline, bytes);
  auto field = [&](const char* label) { return page + (label - vtr_ap_trampoline); };
  auto put32 = [](char* at, std::uint64_t v) {
    const auto x = static_cast<std::uint32_t>(v);
    std::memcpy(at, &x, 4);
  };
  // The GDTR's base: the trampoline's GDT, the 32 bytes before it (vtr_ap_gdt).
  put32(field(vtr_ap_gdtr) + 2,
        trampoline + static_cast<std::uint64_t>(vtr_ap_gdtr - 32 - vtr_ap_trampoline));
  put32(field(vtr_ap_pm32_ptr),
        trampoline + static_cast<std::uint64_t>(vtr_ap_pm32 - vtr_ap_trampoline));
  put32(field(vtr_ap_lm64_ptr),
        trampoline + static_cast<std::uint64_t>(vtr_ap_lm64 - vtr_ap_trampoline));
  auto* params = reinterpret_cast<trampoline_params*>(field(vtr_ap_params));
  params->cr3 = cr3;
  params->cr0 = read_cr(0);
  params->cr4 = read_cr(4);
  params->xcr0 = 0;
  if (params->cr4 & (1u << 18)) { // OSXSAVE: the same enabled state components
    std::uint32_t lo = 0, hi = 0;
    asm volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    params->xcr0 = (std::uint64_t{hi} << 32) | lo;
  }
  params->entry = reinterpret_cast<std::uint64_t>(&vtr_ap_main);
  const std::uint64_t pat = cpu::rdmsr(ia32_pat);

  unsigned next = 1;
  for (unsigned i = 0; i < count; ++i) {
    std::byte* mem = cores[i].memory;
    auto* s = new (mem + state_offset) ap_state{};
    s->block.index = next;
    s->block.stack_guard = reinterpret_cast<std::uint64_t>(mem);
    s->block.stack_bytes = main_stack_bytes;
    s->ist = reinterpret_cast<ist_stack*>(mem + ist_offset);
    s->entry = entry;
    s->arg = arg;
    s->pat = pat;
    s->trampoline = trampoline;
    s->gdt[1] = gdt_code64;
    s->gdt[2] = gdt_data;
    params->stack = reinterpret_cast<std::uint64_t>(mem + stack_offset + main_stack_bytes);
    params->arg = reinterpret_cast<std::uint64_t>(s);

    const std::uint32_t id = cores[i].apic_id;
    const auto sipi = 0x4600u | static_cast<std::uint32_t>(trampoline >> 12);
    send_ipi(id, 0x4500); // INIT, assert
    delay_us(10'000);
    send_ipi(id, sipi);
    if (!await_answer(*s, 1000)) {
      send_ipi(id, sipi);
      (void)await_answer(*s, 100'000);
    }
    cores[i].index = 0;
    if (decide(*s)) {
      other_cores_started = true;
      cores[i].index = next;
      ++next;
    } else {
      send_ipi(id, 0x4500); // back to waiting for SIPI, before the parameters change
      delay_us(10'000);
    }
  }

  tramp_pte = tramp_saved; // every started core dropped its translation (vtr_ap_main)
  asm volatile("invlpg (%0)" ::"r"(trampoline) : "memory");
  return next - 1;
}

} // namespace vtr::x86_64
