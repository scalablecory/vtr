// The crypto library's CPU features on AArch64 (decision 0045): the library never probes
// the CPU; the platform fills crypto::cpu_features and passes it to a provider. The ID
// registers are readable at EL1, and Linux emulates EL0 reads of them (its "CPU feature
// registers" ABI, since 4.11), so the same function serves the UEFI image and a Linux
// process; qemu-user emulates them too.
#pragma once

#include <cstdint>
#include <vtr/crypto/cpu_features.hpp>

namespace vtr::aarch64 {

// ID_AA64ISAR0_EL1.AES, bits 7:4: 0 none, 1 AESE/AESD/AESMC/AESIMC, 2 those and PMULL.
constexpr crypto::cpu_features crypto_features_from_isar0(std::uint64_t isar0) noexcept {
  const unsigned aes = (isar0 >> 4) & 0xf;
  return {.aes = aes >= 1, .clmul = aes >= 2};
}

#if defined(__aarch64__)
inline crypto::cpu_features crypto_features() noexcept {
  std::uint64_t v;
  asm volatile("mrs %0, id_aa64isar0_el1" : "=r"(v));
  return crypto_features_from_isar0(v);
}
#endif

} // namespace vtr::aarch64
