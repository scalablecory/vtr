// Internal to hal/x86_64: what the HAL does with an interrupt, for isr.cpp (x2APIC only) and
// isr_xapic.cpp (either APIC). Compiled with -mgeneral-regs-only: nothing here may include
// a libstdc++ header beyond <cstdint> or touch SSE state.
#pragma once

#include <cstdint>
#include <vtr/x86_64/cpu.hpp>
#include <vtr/x86_64/vectors.hpp>

namespace vtr::x86_64::detail {

[[noreturn]] void fatal_exception(const interrupt_frame& f, std::uint64_t cr2) noexcept;

struct x2apic_eoi {
  void operator()() const noexcept { cpu::wrmsr(0x80b, 0); }
};

// Counts the interrupt, raises its line in the sink, and ends it with `eoi`.
template <class Eoi>
[[gnu::always_inline]] inline void dispatch(interrupt_frame* f, Eoi eoi) noexcept {
  const auto v = f->vector;
  if (v < 32)
    fatal_exception(*f, cpu::read_cr2());
  // This core's counters and sink (an interrupt is taken on the core it targets).
  core_block* const b = this_core_block();
  if (v == timer_vector) {
    ++b->timer_interrupts; // the wakeup from hlt is the point; the loop fires timers
    // Taken, so no longer armed, even where a hypervisor delivered it a little before its
    // tick by this core's TSC.
    b->timer_armed = 0;
    eoi();
    return;
  }
  if (v >= msi_vector_base && v < msi_vector_base + msi_lines) {
    ++b->device_interrupts;
    if (b->pending_word)
      __atomic_fetch_or(b->pending_word, std::uint64_t{1} << (v - msi_vector_base),
                        __ATOMIC_RELEASE);
    eoi();
    return;
  }
  if (v == spurious_vector)
    return; // spurious: no EOI
  eoi();
}

} // namespace vtr::x86_64::detail
