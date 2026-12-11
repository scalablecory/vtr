// The platform-level interrupt controller (RISC-V PLIC specification 1.0.0), as QEMU's
// `virt` board has it: device interrupts for one hart context, delivered as lines of the
// interrupt sink after the machine's software lines. Linked only into an image that calls
// setup: the trap reaches it through a handler pointer.
//
// A source that fires is claimed and handed to the sink as its line, and stays claimed:
// its gateway forwards nothing more from it. The driver that waits on the line services
// its device (so it stops asserting the source) and then calls enable_line, which
// completes the claim: a level-triggered device does not interrupt again and again
// before its driver has run. Enable bits do not change after setup (a completion for a
// disabled source is ignored, specification 1.0.0).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::riscv::plic {

// Register offsets (PLIC specification 1.0.0, chapter 3 memory map).
inline constexpr std::uintptr_t priority_offset = 0x0;     // 4 bytes a source
inline constexpr std::uintptr_t enable_offset = 0x2000;    // 0x80 bytes a context
inline constexpr std::uintptr_t context_offset = 0x200000; // 0x1000 bytes a context
inline constexpr std::uintptr_t claim_offset = 4;          // in a context's block
inline constexpr std::size_t max_sources = 8;              // that this driver routes

struct config {
  std::uintptr_t base = 0;
  unsigned context = 0;                   // the hart's machine-mode context (0 on `virt`)
  std::span<const std::uint16_t> sources; // PLIC source numbers (1 to 1023), at most 8
  unsigned first_line = 0;                // sources[i] is sink line first_line + i
};

// With interrupts masked: priority 1 for each source and 0 for the threshold, the sources
// enabled for the context, the trap's external interrupt handler installed and mie.MEIE
// set. Panics on more than max_sources, a source of 0 or above 1023, lines past the
// sink's or below the software lines' end, or no interrupt sink set yet.
void setup(const config& c) noexcept;
// Completes `line`'s claim after its driver serviced the device, so the source can
// interrupt again. Ignores a line not routed.
void enable_line(unsigned line) noexcept;
// How many sink lines the PLIC routes (0 before setup).
[[nodiscard]] unsigned lines() noexcept;
// Claims of a source not routed (completed, then disabled for good).
[[nodiscard]] std::uint32_t empty_claims() noexcept;

namespace detail {
// The most claims one pass of the handler takes: a PLIC hands each source out at most once
// until it is completed (a routed source stays claimed; one not routed is completed and
// disabled), and there are 1023 sources. The read after that must be 0.
inline constexpr unsigned max_claims = 1023;
// Reads `claim()` until it returns 0, passing each id to `take(id)`. False if it is still
// not 0 after max_claims: a PLIC breaking its specification (stuck, or not a PLIC), which
// would otherwise hold the core in the trap for good (review P9R-15).
template <class Claim, class Take>
bool claim_all(Claim&& claim, Take&& take) noexcept {
  for (unsigned n = 0; n < max_claims; ++n) {
    const std::uint32_t id = claim();
    if (id == 0)
      return true;
    take(id);
  }
  return claim() == 0;
}
} // namespace detail

} // namespace vtr::riscv::plic
