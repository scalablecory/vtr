// The instructions the CPU has for the crypto library (decision 0045, item 9), for every web
// host's TLS and QUIC: the library never probes the CPU and runs portable code unless it is
// told, and portable AES-GCM is some thirty times slower. CPUID and ID_AA64ISAR0_EL1 can be
// read by an image and by a Linux process alike, so one function serves every host.
#pragma once

#include <vtr/crypto/cpu_features.hpp>
#if defined(__x86_64__)
#include <vtr/x86_64/crypto_features.hpp>
#elif defined(__aarch64__)
#include <vtr/aarch64/crypto_features.hpp>
#endif

namespace vtr::web_host {

// This CPU's; none on an architecture the crypto library has no instructions for.
inline crypto::cpu_features cpu_crypto_features() noexcept {
#if defined(__x86_64__)
  return x86_64::crypto_features();
#elif defined(__aarch64__)
  return aarch64::crypto_features();
#else
  return {};
#endif
}

} // namespace vtr::web_host
