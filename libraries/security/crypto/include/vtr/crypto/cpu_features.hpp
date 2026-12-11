// The CPU instructions the crypto code can use, as the platform reports them (decision
// 0045): hal/x86_64 from CPUID, hal/aarch64 from ID_AA64ISAR0_EL1, a hosted composition
// from the OS. The crypto library never probes the CPU itself (that is hardware access,
// which only hal/ and platforms/ may do). The default is "none": the portable code.
#pragma once

namespace vtr::crypto {

struct cpu_features {
  bool aes = false;   // AES-NI on x86-64; FEAT_AES on AArch64
  bool clmul = false; // PCLMULQDQ (with SSSE3) on x86-64; FEAT_PMULL on AArch64
};

} // namespace vtr::crypto
