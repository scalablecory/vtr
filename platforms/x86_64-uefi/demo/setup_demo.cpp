// setup_local_apic_without_timer called after the platform's start set up the APIC in x2APIC
// mode. VTR_SETUP selects: 1 asks for the APIC through its registers, which do not answer in
// that mode, and must panic. 2 turns the APIC off, sets it up through its registers and then in
// x2APIC mode, and an interrupt must arrive after each.
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/x86_64/local_apic.hpp>

namespace {
using namespace vtr;

void setup_apic(bool x2apic) noexcept {
  x86_64::cpu::cli();
  x86_64::setup_local_apic_without_timer(*x86_64::detail::this_core_block(), x2apic);
  x86_64::cpu::sti();
}

#if VTR_SETUP == 2
bool arrives(const char* mode) noexcept {
  const auto before = platform::interrupts_taken().device;
  x86_64::self_interrupt(0);
  for (int i = 0; i < 1'000'000 && platform::interrupts_taken().device == before; ++i)
    x86_64::cpu::pause();
  const bool arrived = platform::interrupts_taken().device == before + 1;
  platform::print("setup demo: %s: an interrupt %s\n", mode, arrived ? "arrives" : "is lost");
  return arrived;
}
#endif
} // namespace

int vtr::platform::app_main() noexcept {
#if VTR_SETUP == 1
  setup_apic(false);
  print("setup taken\n");
  return 0;
#elif VTR_SETUP == 2
  clock timer;
  exec::executor executor{time::clock_ref(timer)};
  exec::interrupt_source lines(executor);
  set_interrupt_sink(&lines);
  constexpr std::uint32_t apic_base = 0x1b; // bits 11 and 10: enabled, x2APIC mode
  x86_64::cpu::wrmsr(apic_base, x86_64::cpu::rdmsr(apic_base) & ~std::uint64_t{0xc00});
  setup_apic(false);
  const bool by_registers = arrives("registers");
  setup_apic(true);
  const bool by_msr = arrives("x2APIC");
  set_interrupt_sink(nullptr);
  if (!by_registers || !by_msr)
    return 1;
  print("setup demo ok\n");
  return 0;
#else
#error "VTR_SETUP must be 1 or 2"
#endif
}
