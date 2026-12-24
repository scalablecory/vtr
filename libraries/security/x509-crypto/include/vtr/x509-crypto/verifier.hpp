// The X.509 signature verifier on vtr::crypto (review P10C-6): x509 names no algorithm
// and takes a `signature_verifier` (decision 0045); this maps x509's signature and key
// algorithms onto crypto's verifiers.
//
// - ecdsa-with-SHA256/384 under a P-256 or P-384 key: crypto's ECDSA with the key's curve,
//   over the signature algorithm's hash. The hash need not be the curve's (a P-384 CA may
//   sign with SHA-256): then the digest is verified (`verify_digest`, bits2int takes the
//   leftmost bits). The signature is the DER Ecdsa-Sig-Value x509 hands over, which
//   crypto decodes strictly.
// - Ed25519: pure Ed25519 over the TBS bytes.
// - sha256/384/512WithRSAEncryption: RSASSA-PKCS1-v1_5; RSASSA-PSS with SHA-256/384/512,
//   MGF1 with the same hash and a salt of the hash's length (the only PSS parameters x509
//   accepts). The modulus and exponent are x509's, without leading zeros.
// - Anything else (a key that cannot make the algorithm, `unsupported`): false.
//
// Pay for use: `Algorithms` selects what is compiled in (a composition that trusts only
// P-256 CAs links no RSA); an algorithm left out verifies nothing (false).
#pragma once

#include <cstdint>
#include <type_traits>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/rsa.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/x509/certificate.hpp>

namespace vtr::x509_crypto {

namespace algorithms {
inline constexpr std::uint32_t ecdsa_p256 = 1u << 0;
inline constexpr std::uint32_t ecdsa_p384 = 1u << 1;
inline constexpr std::uint32_t ed25519 = 1u << 2;
inline constexpr std::uint32_t rsa_pkcs1 = 1u << 3;
inline constexpr std::uint32_t rsa_pss = 1u << 4;
inline constexpr std::uint32_t all = ecdsa_p256 | ecdsa_p384 | ed25519 | rsa_pkcs1 | rsa_pss;
} // namespace algorithms

template <std::uint32_t Algorithms = algorithms::all>
struct basic_verifier {
  static constexpr std::uint32_t enabled = Algorithms;

  [[nodiscard]] bool verify(x509::signature_algorithm alg, const x509::public_key_view& key,
                            x509::bytes message, x509::bytes signature) const noexcept {
    using sa = x509::signature_algorithm;
    using ka = x509::key_algorithm;
    if (!x509::compatible(alg, key.algorithm))
      return false;
    switch (alg) {
    case sa::ecdsa_sha256:
      return key.algorithm == ka::ec_p256 ? ecdsa<crypto::sha256, true>(key, message, signature)
                                          : ecdsa<crypto::sha256, false>(key, message, signature);
    case sa::ecdsa_sha384:
      return key.algorithm == ka::ec_p256 ? ecdsa<crypto::sha384, true>(key, message, signature)
                                          : ecdsa<crypto::sha384, false>(key, message, signature);
    case sa::ed25519:
      if constexpr ((Algorithms & algorithms::ed25519) != 0)
        return crypto::ed25519::verify(key.key, message, signature);
      return false;
    case sa::rsa_pkcs1_sha256:
      return pkcs1<crypto::sha256>(key, message, signature);
    case sa::rsa_pkcs1_sha384:
      return pkcs1<crypto::sha384>(key, message, signature);
    case sa::rsa_pkcs1_sha512:
      return pkcs1<crypto::sha512>(key, message, signature);
    case sa::rsa_pss_sha256:
      return pss<crypto::sha256>(key, message, signature);
    case sa::rsa_pss_sha384:
      return pss<crypto::sha384>(key, message, signature);
    case sa::rsa_pss_sha512:
      return pss<crypto::sha512>(key, message, signature);
    case sa::unsupported:
      break;
    }
    return false;
  }

private:
  // ECDSA with hash H under a P-256 (`p256`) or P-384 key.
  template <class H, bool P256>
  static bool ecdsa(const x509::public_key_view& key, x509::bytes message, x509::bytes sig) {
    using scheme = std::conditional_t<P256, crypto::ecdsa_p256_sha256, crypto::ecdsa_p384_sha384>;
    using scheme_hash = std::conditional_t<P256, crypto::sha256, crypto::sha384>;
    constexpr std::uint32_t bit = P256 ? algorithms::ecdsa_p256 : algorithms::ecdsa_p384;
    if constexpr ((Algorithms & bit) == 0) {
      return false;
    } else if constexpr (std::is_same_v<H, scheme_hash>) {
      return scheme::verify(key.key, message, sig);
    } else {
      const auto digest = H::hash(message);
      return scheme::verify_digest(key.key, digest, sig);
    }
  }

  template <class H>
  static bool pkcs1(const x509::public_key_view& key, x509::bytes message, x509::bytes sig) {
    if constexpr ((Algorithms & algorithms::rsa_pkcs1) == 0)
      return false;
    else
      return crypto::rsa_pkcs1<H>::verify({key.rsa_modulus, key.rsa_exponent}, message, sig);
  }

  template <class H>
  static bool pss(const x509::public_key_view& key, x509::bytes message, x509::bytes sig) {
    if constexpr ((Algorithms & algorithms::rsa_pss) == 0)
      return false;
    else
      return crypto::rsa_pss<H>::verify({key.rsa_modulus, key.rsa_exponent}, message, sig);
  }
};

// Every algorithm of the profile.
using verifier = basic_verifier<>;

static_assert(x509::signature_verifier<verifier>);
static_assert(x509::signature_verifier<basic_verifier<algorithms::ecdsa_p256>>);

} // namespace vtr::x509_crypto
