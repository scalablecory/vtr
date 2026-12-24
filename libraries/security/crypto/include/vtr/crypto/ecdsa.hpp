// ECDSA on P-256 with SHA-256 and P-384 with SHA-384 (FIPS 186-5; TLS 1.3's
// ecdsa_secp256r1_sha256 and ecdsa_secp384r1_sha384, X.509's ecdsa-with-SHA256/384).
//
// Verification (crypto::verifier) takes the public key as an uncompressed SEC 1 point and
// the signature as DER (X9.62 Ecdsa-Sig-Value, the encoding TLS and X.509 carry), decoded
// strictly: short-form lengths, minimal positive INTEGERs, nothing trailing. r and s must
// be in [1, n-1]; high s is accepted (FIPS 186-5 does not require low s). `verify_raw`
// takes IEEE P1363 r || s; `verify_digest` a digest of any hash (bits2int takes its
// leftmost bits), for certificates signed with another hash than the scheme's.
//
// Signing (crypto::signer) uses RFC 6979's deterministic nonce derivation hedged with
// fresh DRBG output (RFC 6979 3.6): k = HMAC_DRBG(key, H(m), extra), so a weak or
// repeated DRBG output does not reveal the key, and fault attacks on deterministic
// signing do not apply. Constant time in the private key and the nonce.
//
// One translation unit per scheme (src/ecdsa_p256.cpp, src/ecdsa_p384.cpp).
#pragma once

#include <array>
#include <cstddef>
#include <expected>
#include <span>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/detail/weierstrass.hpp>
#include <vtr/crypto/error.hpp>
#include <vtr/crypto/input.hpp>
#include <vtr/crypto/key.hpp>
#include <vtr/crypto/secret.hpp>
#include <vtr/crypto/sha2.hpp>

namespace vtr::crypto {

class hmac_drbg;

template <class Curve, hash H>
struct ecdsa {
  static constexpr std::size_t scalar_size = Curve::bits / 8;
  static constexpr std::size_t public_key_size = 1 + 2 * scalar_size;
  static constexpr std::size_t raw_signature_size = 2 * scalar_size;
  static constexpr std::size_t max_signature_size = 2 + 2 * (2 + scalar_size + 1);
  using public_key = std::span<const std::byte>; // 0x04 || X || Y
  using raw_signature = std::array<std::byte, raw_signature_size>;

  // A DER signature.
  struct signature {
    std::array<std::byte, max_signature_size> bytes{};
    std::size_t size = 0;
    [[nodiscard]] std::span<const std::byte> view() const noexcept { return {bytes.data(), size}; }
  };

  [[nodiscard]] static bool verify(public_key key, std::span<const std::byte> message,
                                   std::span<const std::byte> der) noexcept;
  [[nodiscard]] static bool verify_raw(public_key key, std::span<const std::byte> message,
                                       std::span<const std::byte> raw) noexcept;
  [[nodiscard]] static bool verify_digest(public_key key, std::span<const std::byte> digest,
                                          std::span<const std::byte> der) noexcept;
  template <text T>
  [[nodiscard]] static bool verify(public_key key, const T& message,
                                   std::span<const std::byte> der) noexcept {
    return verify(key, bytes_of(message), der);
  }

  // The private key to keep, big-endian; a signer is made of it.
  using key = basic_key<ecdsa, scalar_size>;
  // For basic_key: whether they are above 0 and below the group's order, which is public.
  [[nodiscard]] static bool is_key(std::span<const std::byte, scalar_size> bytes) noexcept;

  class signer {
  public:
    using signature = ecdsa::signature;

    explicit signer(const key& kept) noexcept;
    [[nodiscard]] static std::expected<signer, error> generate(hmac_drbg& drbg) noexcept;
    // A known private key, big-endian: error::invalid_private_key unless 0 < d < n.
    [[nodiscard]] static std::expected<signer, error>
    from_private(std::span<const std::byte, scalar_size> d) noexcept;

    [[nodiscard]] const std::array<std::byte, public_key_size>& public_key() const noexcept {
      return public_;
    }
    [[nodiscard]] std::expected<signature, error>
    sign(hmac_drbg& drbg, std::span<const std::byte> message) const noexcept;
    [[nodiscard]] std::expected<raw_signature, error>
    sign_raw(hmac_drbg& drbg, std::span<const std::byte> message) const noexcept;
    // The same with bytes straight from a source, for a program that signs now and then and
    // keeps no DRBG. Throws: `io_failure` when `chance` cannot deliver; there is then no
    // signature.
    template <random::entropy_source E>
    [[nodiscard]] signature sign(E& chance, input message) const {
      secret<scalar_size> extra;
      detail::fill_or_raise(chance, extra.view());
      const auto s = sign_with(extra.view(), message.view());
      if (!s)
        raise<io_failure>(s.error());
      return *s;
    }

  private:
    signer() noexcept = default;
    // `extra` is RFC 6979 3.6's k'. Fails only with error::retries_exhausted.
    [[nodiscard]] std::expected<raw_signature, error>
    sign_raw_with(std::span<const std::byte, scalar_size> extra,
                  std::span<const std::byte> message) const noexcept;
    [[nodiscard]] std::expected<signature, error>
    sign_with(std::span<const std::byte, scalar_size> extra,
              std::span<const std::byte> message) const noexcept;
    secret<scalar_size> private_;
    std::array<std::byte, public_key_size> public_{};
  };
};

extern template struct ecdsa<detail::p256_params, sha256>;
extern template struct ecdsa<detail::p384_params, sha384>;
using ecdsa_p256_sha256 = ecdsa<detail::p256_params, sha256>;
using ecdsa_p384_sha384 = ecdsa<detail::p384_params, sha384>;

static_assert(verifier<ecdsa_p256_sha256>);
static_assert(signer<ecdsa_p256_sha256::signer>);
static_assert(verifier<ecdsa_p384_sha384>);
static_assert(signer<ecdsa_p384_sha384::signer>);

} // namespace vtr::crypto
