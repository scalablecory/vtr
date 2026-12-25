// Ed25519 (RFC 8032 5.1, pure: no prehash, no context) sign and verify; TLS 1.3's ed25519
// scheme and X.509's id-Ed25519.
//
// Verification (crypto::verifier) is strict where RFC 8032 is: the public key A and R
// are decoded as in 5.1.3 (y >= p refused, x = 0 with the sign bit set refused, no square
// root refused), S must be below L (5.1.7: non-canonical S is malleability). It then
// checks the cofactorless equation [S]B = R + [k]A by encoding [S]B - [k]A and comparing
// it with R's 32 bytes (RFC 8032 5.1.7 permits this form in place of the cofactored
// [8][S]B = [8]R + [8][k]A; Go, OpenSSL and BoringSSL compare an encoding too).
//
// A public key of small order (one of the eight points whose order divides the cofactor;
// 32 zero bytes, a key that was never filled in, are one) is refused, which RFC 8032 does
// not ask for: under such a key a signature that anybody can write fits a part of all
// messages. Not refused: a small-order R, which under any other key only the private key's
// holder can use, and a public key of mixed order, whose holder alone signs for it.
//
// Signing is deterministic (5.1.6): `sign` takes the DRBG only to meet the signer
// contract, and draws nothing. Constant time in the private key.
#pragma once

#include <array>
#include <cstddef>
#include <expected>
#include <span>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/error.hpp>
#include <vtr/crypto/input.hpp>
#include <vtr/crypto/key.hpp>
#include <vtr/crypto/secret.hpp>

namespace vtr::crypto {

class hmac_drbg;

struct ed25519 {
  static constexpr std::size_t seed_size = 32;
  static constexpr std::size_t public_key_size = 32;
  static constexpr std::size_t signature_size = 64;
  using public_key = std::span<const std::byte>;
  using signature = std::array<std::byte, signature_size>;

  [[nodiscard]] static bool verify(public_key key, std::span<const std::byte> message,
                                   std::span<const std::byte> sig) noexcept;
  template <text T>
  [[nodiscard]] static bool verify(public_key key, const T& message,
                                   std::span<const std::byte> sig) noexcept {
    return verify(key, bytes_of(message), sig);
  }

  // The private key to keep (RFC 8032's seed); a signer is made of it.
  using key = basic_key<ed25519, seed_size>;
  // For basic_key: anything but zeros.
  [[nodiscard]] static bool is_key(std::span<const std::byte, seed_size> bytes) noexcept {
    return detail::any_set(bytes);
  }

  class signer {
  public:
    using signature = ed25519::signature;

    explicit signer(const key& kept) noexcept : signer(from_seed(kept.view())) {}
    [[nodiscard]] static std::expected<signer, error> generate(hmac_drbg& drbg) noexcept;
    // The 32-byte private key (RFC 8032's seed). Zeros are taken too: `key` refuses them.
    [[nodiscard]] static signer from_seed(std::span<const std::byte, seed_size> seed) noexcept;

    [[nodiscard]] const std::array<std::byte, public_key_size>& public_key() const noexcept {
      return public_;
    }
    [[nodiscard]] signature sign(std::span<const std::byte> message) const noexcept;
    template <text T>
    [[nodiscard]] signature sign(const T& message) const noexcept {
      return sign(bytes_of(message));
    }
    [[nodiscard]] std::expected<signature, error>
    sign(hmac_drbg&, std::span<const std::byte> message) const noexcept {
      return sign(message);
    }

  private:
    signer() noexcept = default;
    secret<32> scalar_; // the clamped scalar s (little-endian)
    secret<32> prefix_; // the second half of SHA-512(seed)
    std::array<std::byte, public_key_size> public_{};
  };
};

static_assert(verifier<ed25519>);
static_assert(signer<ed25519::signer>);

} // namespace vtr::crypto
