// TSC arithmetic: the KVM paravirtual clock's frequency, and the tick scaling (shared with
// the other machines as time::tick_scale). Separate from machine.cpp so the arithmetic is
// tested on the host (tests/tsc_math_test.cpp).
#pragma once

#include <cstdint>
#include <vtr/time/tick_scale.hpp>

namespace vtr::x86_64 {

// A frequency a hypervisor published, or 0 (calibrate instead) if it is outside 1 MHz to
// 100 GHz: a garbage frequency makes every timer wrong.
constexpr std::uint64_t plausible_tsc_hz(std::uint64_t hz) noexcept {
  return hz >= 1'000'000 && hz <= 100'000'000'000 ? hz : 0;
}

// The TSC frequency from KVM's paravirtual clock: base = 1e9 * 2^32 / tsc_to_system_mul,
// scaled by 2^-shift. 0 (calibrate instead) for a shift that would shift by 64 or more or
// lose the high bits, and for an implausible result: the page is the hypervisor's to write.
constexpr std::uint64_t kvmclock_hz(std::uint64_t base, int shift) noexcept {
  std::uint64_t hz = 0;
  if (shift >= 0)
    hz = shift >= 64 ? 0 : base >> shift;
  else if (shift > -64 && base <= (~std::uint64_t{0} >> -shift))
    hz = base << -shift;
  return plausible_tsc_hz(hz);
}

using tsc_scale = time::tick_scale;

} // namespace vtr::x86_64
