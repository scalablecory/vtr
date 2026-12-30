// Internal to hal/x86_64: the local APIC's memory-mapped registers (Intel SDM volume 3,
// "Local APIC Register Address Map"), for xapic.cpp and isr_xapic.cpp. Includes nothing
// beyond <cstdint>, so not vtr::regs either: isr_xapic.cpp is compiled with
// -mgeneral-regs-only, which rejects libstdc++'s headers.
#pragma once

#include <cstdint>

namespace vtr::x86_64::detail {

// The architectural address, between 3 and 4 GiB, where the page tables leave all but RAM
// uncached.
inline constexpr std::uint64_t xapic_address = 0xfee00000;
enum xapic_offset : std::uint64_t {
  xapic_id = 0x20, // the id in bits 31:24
  xapic_tpr = 0x80,
  xapic_eoi = 0xb0,
  xapic_svr = 0xf0,
  xapic_icr_low = 0x300, // writing it sends; bit 12 is set while a send is pending
  xapic_icr_high = 0x310,
  xapic_lvt_timer = 0x320,
};
inline volatile std::uint32_t& xapic_register(xapic_offset offset) noexcept {
  return *reinterpret_cast<volatile std::uint32_t*>(xapic_address + offset);
}

// True once the boot core has enabled its APIC through these registers: every core uses
// them from then on. Written by setup before any other core runs (isr_xapic.cpp).
extern bool xapic_enabled;

} // namespace vtr::x86_64::detail
