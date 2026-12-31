// Booting on a CPU without the x2APIC or the TSC-deadline timer, for an image with another
// timer source (hal/hyperv's synthetic timers). setup_cpu and each core start_cores starts
// need both features; where one is missing they call vtr_local_apic_fallback, whose
// default panics with the feature's name.
//
// Pay for use: the default is a weak symbol. A component with a timer of its own defines
// the function in the object that holds the timer, so only an image that uses the timer
// links it; it checks that the timer exists, panics if not, and calls
// setup_local_apic_without_timer. That call links the memory-mapped APIC (src/xapic.cpp,
// src/isr_xapic.cpp), whose interrupt entry, self_interrupt, interrupt_apic and
// core-start IPIs replace the x2APIC-only ones and choose between the two at run time.
//
// An image that links it cannot also define an interrupt hook (interrupt_hook.hpp): both
// define the interrupt entry's route, and the link fails with a duplicate symbol.
#pragma once

#include <cstdint>
#include <vtr/x86_64/vectors.hpp>

namespace vtr::x86_64 {

// CPUID leaf 1's ECX, as the fallback receives it.
inline constexpr std::uint32_t cpuid1_x2apic = 1u << 21;
inline constexpr std::uint32_t cpuid1_tsc_deadline = 1u << 24;

// What setup does on a core whose CPUID leaf 1 ECX (`cpuid1_ecx`) lacks one of the two bits
// above. On the core itself, interrupts disabled, `core` its block. Returns with the local
// APIC enabled, or panics.
extern "C" void vtr_local_apic_fallback(detail::core_block& core,
                                        std::uint32_t cpuid1_ecx) noexcept;

// For a fallback: enables this core's local APIC with its own timer masked, in x2APIC mode if
// `x2apic` (the CPU has it), else through its registers at 0xfee00000, and fills in `core`'s
// APIC id and MSI address. Without the x2APIC interrupts are sent and ended through Hyper-V's
// MSRs where it recommends them, and the boot core prints which way it is.
// x86_64::idle_source does not work after it: nothing arms its timer.
// Panics if the APIC's registers are anywhere else (the page tables map only that address
// uncached), if they are asked for while the APIC is in x2APIC mode, or in the cases setup_cpu
// documents for the x2APIC. Called again, the last mode asked for holds; every core uses the
// boot core's.
void setup_local_apic_without_timer(detail::core_block& core, bool x2apic) noexcept;

} // namespace vtr::x86_64
