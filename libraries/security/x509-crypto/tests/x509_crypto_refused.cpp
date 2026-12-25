// What must not compile, one per VTR_CASE (CMakeLists.txt): a certificate from a source that
// repeats itself, and a chain that is judged at a time that is not in whole seconds since 1970;
// case 0 has the right ones, and compiles.
#include <chrono>
#include <vtr/random/entropy.hpp>
#include <vtr/random/predictable.hpp>
#include <vtr/x509-crypto/chain.hpp>
#include <vtr/x509-crypto/own_certificate.hpp>

using namespace vtr;
using namespace std::chrono;

void use(const x509_crypto::own_certificate::key& key, system_clock::time_point now) {
  random::seeded_source source(1);
#if VTR_CASE == 0
  random::predictable_on_purpose chance(source);
  (void)x509_crypto::own_certificate("a.local", key, chance);
  (void)x509_crypto::verify_chain_for("a.local", {}, {}, floor<seconds>(now));
#elif VTR_CASE == 1
  (void)x509_crypto::own_certificate("a.local", key, source);
#elif VTR_CASE == 2
  (void)x509_crypto::verify_chain_for("a.local", {}, {}, now);
#endif
}
