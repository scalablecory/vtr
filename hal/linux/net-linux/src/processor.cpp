// What the processor has for cryptography, asked as a process asks it. A file of its own, so that a
// program without TLS links nothing of it. hal/x86_64 and hal/aarch64 ask the same for an image.
#include <vtr/net/system_network.hpp>

#if defined(__x86_64__)
#include <cpuid.h>
#elif defined(__aarch64__)
#include <asm/hwcap.h>
#include <sys/auxv.h>
#endif

namespace vtr::net {

namespace {

crypto::cpu_features ask_processor() noexcept {
#if defined(__x86_64__)
  unsigned a = 0, b = 0, c = 0, d = 0;
  if (__get_cpuid(1, &a, &b, &c, &d) == 0)
    return {};
  // GHASH also swaps bytes, with SSSE3.
  return {.aes = (c & bit_AES) != 0, .clmul = (c & bit_PCLMUL) != 0 && (c & bit_SSSE3) != 0};
#elif defined(__aarch64__)
  const unsigned long has = ::getauxval(AT_HWCAP);
  return {.aes = (has & HWCAP_AES) != 0, .clmul = (has & HWCAP_PMULL) != 0};
#else
  return {};
#endif
}

} // namespace

crypto::cpu_features system_network::crypto_features() noexcept {
  static const crypto::cpu_features kept = ask_processor();
  return kept;
}

} // namespace vtr::net
