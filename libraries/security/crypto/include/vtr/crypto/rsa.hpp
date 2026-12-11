// RSA signature verification (RFC 8017): RSASSA-PKCS1-v1_5 (TLS 1.3's rsa_pkcs1_sha256/
// 384/512 in certificates, X.509's sha256WithRSAEncryption and the like) and RSASSA-PSS
// with MGF1 over the same hash and a salt as long as the hash (TLS 1.3's
// rsa_pss_rsae_sha256/384/512 and rsa_pss_pss_*). Verification only: the project's
// servers sign with ECDSA or Ed25519 (decision 0045).
//
// Keys: a modulus of 2048 to 4096 bits (big-endian; leading zero bytes, as in a DER
// INTEGER, are ignored), odd, and an odd public exponent from 3 to 2^64 - 1. Anything
// else, and a signature that is not exactly the modulus length or not below it, is false.
// PKCS#1 v1.5 rebuilds the expected encoding and compares it whole (a DigestInfo without
// the NULL parameters is refused). Public data only: the operation is variable time.
//
// One translation unit per padding (src/rsa_pkcs1.cpp, src/rsa_pss.cpp).
#pragma once

#include <cstddef>
#include <span>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/sha2.hpp>

namespace vtr::crypto {

struct rsa_public_key {
  std::span<const std::byte> modulus;
  std::span<const std::byte> exponent;
};

template <hash H>
struct rsa_pkcs1 {
  using public_key = rsa_public_key;
  [[nodiscard]] static bool verify(const public_key& key, std::span<const std::byte> message,
                                   std::span<const std::byte> sig) noexcept;
  // A digest of H (any other length is false).
  [[nodiscard]] static bool verify_digest(const public_key& key, std::span<const std::byte> digest,
                                          std::span<const std::byte> sig) noexcept;
};

template <hash H>
struct rsa_pss {
  using public_key = rsa_public_key;
  // Salt length = H's digest length (RFC 8446 4.2.3).
  [[nodiscard]] static bool verify(const public_key& key, std::span<const std::byte> message,
                                   std::span<const std::byte> sig) noexcept;
  // A digest of H with an explicit salt length (X.509's RSASSA-PSS-params).
  [[nodiscard]] static bool verify_digest(const public_key& key, std::span<const std::byte> digest,
                                          std::span<const std::byte> sig,
                                          std::size_t salt_length) noexcept;
};

extern template struct rsa_pkcs1<sha256>;
extern template struct rsa_pkcs1<sha384>;
extern template struct rsa_pkcs1<sha512>;
extern template struct rsa_pss<sha256>;
extern template struct rsa_pss<sha384>;
extern template struct rsa_pss<sha512>;
using rsa_pkcs1_sha256 = rsa_pkcs1<sha256>;
using rsa_pkcs1_sha384 = rsa_pkcs1<sha384>;
using rsa_pkcs1_sha512 = rsa_pkcs1<sha512>;
using rsa_pss_sha256 = rsa_pss<sha256>;
using rsa_pss_sha384 = rsa_pss<sha384>;
using rsa_pss_sha512 = rsa_pss<sha512>;

static_assert(verifier<rsa_pkcs1_sha256>);
static_assert(verifier<rsa_pss_sha256>);

} // namespace vtr::crypto
