// Internal to hal/x86_64: the per-core setup machine.cpp does for the boot core and
// smp.cpp for each core it starts (decision 0037).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/x86_64/vectors.hpp>

namespace vtr::x86_64::detail {

// The 64-bit TSS: only the interrupt stack table is used (no privilege changes, no I/O
// bitmap).
struct [[gnu::packed]] task_state {
  std::uint32_t reserved0;
  std::uint64_t rsp[3];
  std::uint64_t reserved1;
  std::uint64_t ist[7];
  std::uint64_t reserved2;
  std::uint16_t reserved3, iopb;
};
static_assert(sizeof(task_state) == 104);

// Exceptions that must not use the interrupted stack: a double fault (the stack overflowed
// into its guard, so pushing the #PF frame faulted again), NMI and machine check (they
// arrive at any instruction, including one that just moved rsp somewhere odd). Each has a
// stack of its own, selected through the TSS (IST 1 to 3).
inline constexpr std::size_t ist_bytes = 16 * 1024;
using ist_stack = std::byte[ist_bytes];

// A core's GDT: null, 0x08 64-bit code, 0x10 data, 0x18 and 0x20 its TSS (16 bytes).
using gdt_table = std::uint64_t[5];
inline constexpr std::uint64_t gdt_code64 = 0x00af9a000000ffffull, gdt_data = 0x00cf92000000ffffull;

// Loads `gdt` and reloads the segment registers (GS and FS to null: the GS base MSR is
// set after).
void load_gdt(gdt_table& gdt) noexcept;
// Fills `tss` with the three exception stacks `ist` and loads it through `gdt`.
void load_tss(gdt_table& gdt, task_state& tss, ist_stack* ist) noexcept;
// Loads the IDT every core shares (built by the boot core's setup).
void load_idt_shared() noexcept;
// Points IA32_GS_BASE at `b` (b.self = &b).
void enter_core_block(core_block& b) noexcept;
// This core's x2APIC with the TSC-deadline timer, or vtr_local_apic_fallback
// (local_apic.hpp) on a CPU without both. Panics as setup_cpu documents.
void setup_local_apic(core_block& b) noexcept;
// x2APIC mode, this core's id and MSI address into `b`, the spurious vector, and
// `lvt_timer` as the timer's local vector table entry. Panics if no MSI can name the id.
void enable_x2apic(core_block& b, std::uint32_t lvt_timer) noexcept;
// Sends `command` (the interrupt command register's low half: INIT, SIPI) to the core with
// this APIC id. What was stored before is visible to that core. Weak in smp.cpp:
// xapic.cpp replaces it.
void send_ipi(std::uint32_t apic_id, std::uint32_t command) noexcept;

// Paging (the tables every core shares).
extern std::uint64_t pml4[512];
std::uint64_t& entry_4k(std::uint64_t addr) noexcept;
void unmap_page(std::uint64_t addr) noexcept;
// Maps a GiB with one entry, unless it is mapped already.
void map_gib(std::uint64_t gib, bool uncached) noexcept;
// Drops this core's translation of `addr`, whose entry was changed. Weak in machine.cpp: a test
// in a host process, where the instruction faults, has its own.
void forget_translation(std::uint64_t addr) noexcept;
// Set once a second core runs: from then on, changing a present page-table entry would
// need a TLB shootdown the machine does not do, so those changes assert it is clear.
extern bool other_cores_started;
#if VTR_MAX_CORES > 1
// console.cpp: from here on, writes to the console are serialized across cores.
void share_console() noexcept;
#endif

} // namespace vtr::x86_64::detail
