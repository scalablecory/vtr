// The accelerated AES-GCM instructions of the machine that runs a test, a benchmark or a fuzz
// target. These may ask the CPU; crypto may not, and takes crypto::cpu_features from its caller.
#pragma once

#if defined(__aarch64__) && defined(__linux__)
#include <sys/auxv.h>
#elif defined(__x86_64__)
#include <cpuid.h>
#endif

namespace vtr::testing {

// `Features` is crypto::cpu_features, a template parameter so that this library needs no crypto.
template <class Features>
Features cpu_aes() noexcept {
#if defined(__x86_64__)
  // CPUID itself: __builtin_cpu_supports needs the compiler's runtime library, which a
  // Windows program does not link.
  unsigned a = 0, b = 0, c = 0, d = 0;
  if (!__get_cpuid(1, &a, &b, &c, &d))
    return {};
  const bool pclmul = (c & bit_PCLMUL) != 0;
  return {.aes = (c & bit_AES) != 0 && pclmul, .clmul = pclmul && (c & bit_SSSE3) != 0};
#elif defined(__aarch64__) && defined(__linux__)
  const unsigned long hw = getauxval(AT_HWCAP);
  return {.aes = (hw & (1ul << 3)) != 0, .clmul = (hw & (1ul << 4)) != 0}; // HWCAP_AES, PMULL
#else
  return {};
#endif
}

} // namespace vtr::testing
