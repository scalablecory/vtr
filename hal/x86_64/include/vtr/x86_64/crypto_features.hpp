// The crypto library's CPU features on x86-64 (decision 0045): the library never probes
// the CPU; the platform fills crypto::cpu_features and passes it to a provider. CPUID is
// unprivileged, so the same function serves the UEFI image and a Linux process; the
// instructions use the SSE registers, which every x86-64 OS saves.
#pragma once

#include <vtr/crypto/cpu_features.hpp>
#include <vtr/x86_64/cpu.hpp>

namespace vtr::x86_64 {

// From CPUID leaf 1's ECX: the leaf's bits as a separate function so a test can check the
// mapping without the host's CPU.
constexpr crypto::cpu_features crypto_features_from_leaf1(std::uint32_t ecx) noexcept {
  const bool aesni = (ecx >> 25) & 1, pclmul = (ecx >> 1) & 1, ssse3 = (ecx >> 9) & 1;
  // The GHASH path byte-swaps blocks with PSHUFB (SSSE3), so clmul needs both.
  return {.aes = aesni, .clmul = pclmul && ssse3};
}

inline crypto::cpu_features crypto_features() noexcept {
  return crypto_features_from_leaf1(cpu::cpuid(1).ecx);
}

} // namespace vtr::x86_64
