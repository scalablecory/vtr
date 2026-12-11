// The crypto feature probe: the ID_AA64ISAR0_EL1 field mapping on any host, and on an
// AArch64 host (linux-aarch64 under qemu-user) the register read against the kernel's
// HWCAP view of the same features.
#include <vtr/aarch64/crypto_features.hpp>
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/testing/testing.hpp>
#if defined(__aarch64__)
#include <sys/auxv.h>
#endif

using namespace vtr;

TEST_CASE("aarch64: crypto features from ID_AA64ISAR0_EL1.AES") {
  static_assert(!aarch64::crypto_features_from_isar0(0).aes);
  CHECK(aarch64::crypto_features_from_isar0(0x10).aes);
  CHECK(!aarch64::crypto_features_from_isar0(0x10).clmul);
  CHECK(aarch64::crypto_features_from_isar0(0x20).aes);
  CHECK(aarch64::crypto_features_from_isar0(0x20).clmul);
  // Other fields do not leak in.
  CHECK(!aarch64::crypto_features_from_isar0(0xffff'ffff'ffff'ff0full).aes);
}

#if defined(__aarch64__) // the register read exists only on an AArch64 build
TEST_CASE("aarch64: crypto features on this host match HWCAP") {
  const auto f = aarch64::crypto_features();
  const unsigned long hw = getauxval(AT_HWCAP);
  CHECK_EQ(f.aes, (hw & (1ul << 3)) != 0);   // HWCAP_AES
  CHECK_EQ(f.clmul, (hw & (1ul << 4)) != 0); // HWCAP_PMULL
  if (!f.aes || !f.clmul)
    SKIP("this CPU lacks the AES or PMULL instructions");
  const std::byte key[16] = {};
  CHECK(crypto::aes128_gcm(key, f).implementation() == crypto::detail::gcm_impl::arm);
}
#endif
