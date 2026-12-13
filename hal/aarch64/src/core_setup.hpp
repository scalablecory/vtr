// Internal to hal/aarch64: the per-core state machine.cpp keeps for the boot core and
// smp.cpp for each core it starts (decision 0037).
#pragma once

#include <cstdint>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/aarch64/page_tables.hpp>
#include <vtr/arm/gicv2.hpp>
#include <vtr/regs/regs.hpp>

extern "C" char vtr_a64_vectors[];

namespace vtr::aarch64::detail {

// One per core, at TPIDR_EL1: what the interrupt handler and the per-core services use.
// Only its own core writes it.
struct core_block {
  std::uint64_t* pending_word = nullptr; // the interrupt sink's pending bits, or null
  interrupt_counts counts{};
  std::uint64_t stack_guard = 0; // the unmapped page below this core's main stack
  std::uint64_t stack_bytes = 0;
  std::uint64_t mpidr = 0;
  std::uint32_t index = 0;     // 0 for the boot core
  std::uint32_t spi_first = 0; // this core's v2m SPIs: its interrupt lines
  std::uint32_t spi_count = 0;
  // The top of this core's exception stack, until the first exception taken on SP_EL1
  // (always fatal: handlers run with exceptions masked): that entry restarts SP_EL1 here
  // and clears it. An exhausted exception stack would otherwise fault again on the entry
  // frame, forever (M3 review M3A-8); the handler's frames below are abandoned, since
  // fatal() never returns. Read by the vectors (vectors.cpp) at a fixed offset.
  std::uint64_t fatal_top = 0;
  // Lines interrupt_core raised here and the doorbell interrupt has not yet moved to the
  // sink (any core sets bits, atomically; this one takes them).
  std::uint64_t doorbell = 0;
  std::uint8_t gic_mask = 0; // this core's CPU interface bit (GICD_ITARGETSR), 0 without a GIC
};
inline constexpr std::size_t core_block_fatal_top = 80; // vectors.cpp asserts it
inline core_block* this_core_block() noexcept {
  return reinterpret_cast<core_block*>(VTR_AARCH64_MRS("tpidr_el1"));
}
inline void enter_core_block(core_block& b) noexcept {
  VTR_AARCH64_MSR("tpidr_el1", reinterpret_cast<std::uint64_t>(&b));
}

using bus = regs::mmio_bus<>;
using gic_type = gic::gicv2<bus, bus>;
gic_type& gic() noexcept;
const gic::msi_frame& msi_frame() noexcept;
const machine_description& description() noexcept;
identity_map& map() noexcept;
// TCR_EL1 and SCTLR_EL1 as setup left them on the boot core.
std::uint64_t tcr_value() noexcept;
core_block& boot_core() noexcept;
// Set once a second core runs; from then on unmapping (which may split a live block
// without break-before-make) asserts it is clear.
extern bool other_cores_started;
// console.cpp: from here on, writes to the console are serialized across cores.
void share_console() noexcept;
// Every running core's block by index (the boot core's at 0), and how many run: a
// started core's block is stored before `running` counts it (release), so a core that
// reads `running` (acquire) finds the block.
extern core_block* core_blocks[1 + max_started_cores];
extern unsigned running_cores; // atomic accesses only
// The doorbell's interrupt was taken on this core: moves its doorbell bits to its sink
// (they stay in the doorbell while it has none).
void take_doorbell(core_block& b) noexcept;
// A taken SPI or SGI other than the timer and the v2m lines: the doorbell SGI, or a wired
// SPI bound on this core. False if nothing here claims it.
bool claim_interrupt(core_block& b, std::uint32_t id) noexcept;

} // namespace vtr::aarch64::detail
