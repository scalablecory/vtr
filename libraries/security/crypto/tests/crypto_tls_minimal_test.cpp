// The public-key part of a minimal TLS 1.3 server (decision 0045's pay-for-use case): an
// HMAC-DRBG, an X25519 key share agreed with a peer's, and an ECDSA P-256
// CertificateVerify-style signature checked by the verifier. It names nothing else, so it
// links no P-384, Ed25519 or RSA code; crypto_footprint_tls_minimal checks that on this
// binary.
#include <string_view>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/x25519.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

TEST_CASE("crypto: a DRBG, an X25519 agreement and a P-256 signature work with nothing else "
          "linked") {
  using namespace vtr;
  random::seeded_source entropy(2026);
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  REQUIRE(drbg.has_value());
  const auto server = crypto::x25519::generate(*drbg);
  const auto client = crypto::x25519::generate(*drbg);
  REQUIRE(server && client);
  const auto from_server = server->agree(client->public_key());
  const auto from_client = client->agree(server->public_key());
  REQUIRE(from_server && from_client);
  CHECK(crypto::equal(from_server->view(), from_client->view()));

  const auto key = crypto::ecdsa_p256_sha256::signer::generate(*drbg);
  REQUIRE(key.has_value());
  constexpr std::string_view transcript = "TLS 1.3, server CertificateVerify";
  const auto message = std::as_bytes(std::span(transcript));
  const auto signature = key->sign(*drbg, message);
  REQUIRE(signature.has_value());
  CHECK(crypto::ecdsa_p256_sha256::verify(key->public_key(), message, signature->view()));
}
