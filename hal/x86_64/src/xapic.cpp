// The local APIC of an image whose timer is not the APIC's own (local_apic.hpp): x2APIC
// mode where the CPU has it, else the memory-mapped registers, two of them through Hyper-V's
// MSRs where it recommends that. In its own file so that an image without such a timer links
// none of it. The interrupt functions here replace the weak x2APIC-only ones of machine.cpp
// and smp.cpp.
#include "xapic.hpp"
#include "core_setup.hpp"
#include <vtr/x86_64/hypervisor.hpp>
#include <vtr/x86_64/local_apic.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::x86_64 {
namespace {

constexpr std::uint32_t ia32_apic_base = 0x1b, x2apic_icr = 0x830;
constexpr std::uint32_t lvt_masked = 1u << 16;

// Writes the interrupt command register: a fixed interrupt or a core-start message.
void send(std::uint32_t apic_id, std::uint32_t command) noexcept {
  // What the receiver is to find must be visible before the interrupt can arrive, and a
  // write to the x2APIC register is not serializing.
  asm volatile("mfence; lfence" ::: "memory");
  if (!detail::xapic_enabled) {
    cpu::wrmsr(x2apic_icr, (std::uint64_t{apic_id} << 32) | command);
    return;
  }
  if (detail::xapic_by_msr) {
    cpu::wrmsr(detail::hyperv_icr_msr, (std::uint64_t{apic_id} << 56) | command);
    return;
  }
  // Two registers: an interrupt handler that sent one between the two writes would
  // redirect this one.
  std::uint64_t flags = 0;
  asm volatile("pushfq; popq %0; cli" : "=r"(flags)::"memory");
  constexpr std::uint32_t send_pending = 1u << 12;
  constexpr int bound = 1'000'000; // register reads: well over the microseconds a bus takes
  int reads = 0;
  while (detail::xapic_register(detail::xapic_icr_low) & send_pending) {
    if (++reads == bound)
      panic("the local APIC did not send its last interrupt");
    cpu::pause();
  }
  detail::xapic_register(detail::xapic_icr_high) = apic_id << 24;
  detail::xapic_register(detail::xapic_icr_low) = command;
  constexpr std::uint64_t interrupts_enabled = 1u << 9;
  if (flags & interrupts_enabled)
    cpu::sti();
}

} // namespace

void setup_local_apic_without_timer(detail::core_block& b, bool x2apic) noexcept {
  if (x2apic) {
    detail::enable_x2apic(b, lvt_masked);
    if (b.index == 0)
      detail::xapic_enabled = false; // the registers no longer answer
    return;
  }
  const std::uint64_t base = cpu::rdmsr(ia32_apic_base);
  if ((base & (1u << 10)) != 0)
    panic("the local APIC is in x2APIC mode: its registers do not answer");
  constexpr std::uint64_t address_bits = ((std::uint64_t{1} << 52) - 1) & ~std::uint64_t{0xfff};
  if ((base & address_bits) != detail::xapic_address)
    panic("the local APIC's registers are not at 0xfee00000");
  cpu::wrmsr(ia32_apic_base, base | (1u << 11));
  if (b.index == 0) {
    detail::xapic_by_msr = hyperv_apic_msrs([](std::uint32_t leaf) { return cpu::cpuid(leaf); });
    detail::xapic_enabled = true;
    print("vtr: no x2APIC: interrupts are sent and ended through %s\n",
          detail::xapic_by_msr ? "Hyper-V's MSRs" : "the APIC's memory-mapped registers");
  }
  b.apic_id = detail::xapic_register(detail::xapic_id) >> 24;
  b.msi_address = msi_address(b.apic_id, false);
  detail::xapic_register(detail::xapic_tpr) = 0;
  detail::xapic_register(detail::xapic_svr) = 0x100 | spurious_vector;
  detail::xapic_register(detail::xapic_lvt_timer) = lvt_masked;
}

void self_interrupt(unsigned line) noexcept { interrupt_apic(this_apic_id(), line); }

void interrupt_apic(std::uint32_t apic_id, unsigned line) noexcept {
  VTR_ASSERT(line < exec::interrupt_source::max_lines);
  send(apic_id, msi_vector_base + line); // fixed delivery, physical destination, edge
}

void detail::send_ipi(std::uint32_t apic_id, std::uint32_t command) noexcept {
  send(apic_id, command);
}

} // namespace vtr::x86_64
