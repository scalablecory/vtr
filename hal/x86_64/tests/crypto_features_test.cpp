// The crypto feature probe: the CPUID bit mapping, and the probe on this host against the
// compiler runtime's own view of the CPU.
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x86_64/crypto_features.hpp>

using namespace vtr;

TEST_CASE("x86_64: crypto features from CPUID leaf 1") {
  constexpr std::uint32_t aes = 1u << 25, pclmul = 1u << 1, ssse3 = 1u << 9;
  static_assert(!x86_64::crypto_features_from_leaf1(0).aes);
  CHECK(x86_64::crypto_features_from_leaf1(aes).aes);
  CHECK(!x86_64::crypto_features_from_leaf1(aes).clmul);
  CHECK(!x86_64::crypto_features_from_leaf1(pclmul).clmul); // needs SSSE3 as well
  CHECK(x86_64::crypto_features_from_leaf1(pclmul | ssse3).clmul);
  CHECK(!x86_64::crypto_features_from_leaf1(pclmul | ssse3).aes);
}

TEST_CASE("x86_64: crypto features on this host match the CPU and select AES-NI") {
  const auto f = x86_64::crypto_features();
  CHECK_EQ(f.aes, __builtin_cpu_supports("aes") != 0);
  CHECK_EQ(f.clmul, __builtin_cpu_supports("pclmul") && __builtin_cpu_supports("ssse3"));
  if (!f.aes || !f.clmul)
    SKIP("this CPU lacks AES-NI or PCLMULQDQ");
  const std::byte key[16] = {};
  CHECK(crypto::aes128_gcm(key, f).implementation() == crypto::detail::gcm_impl::x86);
}
