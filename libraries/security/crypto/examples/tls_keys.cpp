// Standalone example: the public-key part of a minimal TLS 1.3 server (decision 0045's
// pay-for-use case): an HMAC-DRBG seeded from the OS entropy source's stand-in, an X25519
// key share agreed with a peer's, and an ECDSA P-256 CertificateVerify-style signature
// checked by the verifier. It names nothing else, so it links no P-384, Ed25519 or RSA
// code; crypto_footprint_tls_minimal checks that on the binary.
#include <cstdio>
#include <string_view>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/x25519.hpp>
#include <vtr/random/entropy.hpp>

int main() {
  using namespace vtr;
  // A real composition passes the platform source (getrandom, RDSEED); the example uses
  // the deterministic one so its output is reproducible.
  random::seeded_source entropy(2026);
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  if (!drbg)
    return 1;
  auto server = crypto::x25519::generate(*drbg);
  auto client = crypto::x25519::generate(*drbg);
  if (!server || !client)
    return 1;
  const auto s1 = server->agree(client->public_key());
  const auto s2 = client->agree(server->public_key());
  if (!s1 || !s2 || !crypto::equal(s1->view(), s2->view()))
    return 1;
  auto key = crypto::ecdsa_p256_sha256::signer::generate(*drbg);
  if (!key)
    return 1;
  constexpr std::string_view transcript = "TLS 1.3, server CertificateVerify";
  const auto msg = std::as_bytes(std::span(transcript));
  const auto sig = key->sign(*drbg, msg);
  if (!sig || !crypto::ecdsa_p256_sha256::verify(key->public_key(), msg, sig->view()))
    return 1;
  std::printf("x25519 agreed, ecdsa p-256 signature of %zu bytes verified\n", sig->size);
  return 0;
}
