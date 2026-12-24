// A source that repeats itself makes no key, no box and no signature: one use per VTR_CASE,
// which must not compile (CMakeLists.txt); case 0 says that it is on purpose, and compiles.
#include <vtr/crypto/box.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/predictable.hpp>

using namespace vtr;

void use(const crypto::box::key& key, const crypto::ecdsa_p256_sha256::signer& signer) {
  random::seeded_source source(1);
#if VTR_CASE == 0
  random::predictable_on_purpose chance(source);
  (void)crypto::box::key::generate(chance);
  (void)crypto::box(key, chance);
  (void)signer.sign(chance, "text");
#elif VTR_CASE == 1
  (void)crypto::box::key::generate(source);
#elif VTR_CASE == 2
  (void)crypto::box(key, source);
#elif VTR_CASE == 3
  (void)signer.sign(source, "text");
#endif
}
