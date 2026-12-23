// The accelerated AES-GCM instructions of the machine that runs a test or a fuzz target.
// These may ask the CPU; the library may not, and takes cpu_features from its caller.
#pragma once

#include <vtr/crypto/aes_gcm.hpp>
#if defined(__aarch64__) && defined(__linux__)
#include <sys/auxv.h>
#endif

namespace vtr::crypto::testing {

inline cpu_features host_features() {
#if defined(__x86_64__)
  return {.aes = __builtin_cpu_supports("aes") && __builtin_cpu_supports("pclmul"),
          .clmul = __builtin_cpu_supports("pclmul") && __builtin_cpu_supports("ssse3")};
#elif defined(__aarch64__) && defined(__linux__)
  const unsigned long hw = getauxval(AT_HWCAP);
  return {.aes = (hw & (1ul << 3)) != 0, .clmul = (hw & (1ul << 4)) != 0}; // HWCAP_AES, PMULL
#else
  return {};
#endif
}

} // namespace vtr::crypto::testing
