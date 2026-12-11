// X25519 (RFC 7748) as a TLS 1.3 key-exchange share (crypto::key_exchange).
//
// `generate` draws a 32-byte private key from the DRBG; the public key is X25519(k, 9).
// `agree` takes the peer's 32 bytes (any other length is error::invalid_public_key), and
// refuses an all-zero result (error::zero_shared_secret; RFC 7748 6.1 and RFC 8446 7.4.2:
// a small-order peer key). Non-canonical peer values (u >= p, the top bit set) are
// reduced, as RFC 7748 5 requires. Constant time in the private key.
#pragma once

#include <array>
#include <cstddef>
#include <expected>
#include <span>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/error.hpp>
#include <vtr/crypto/secret.hpp>

namespace vtr::crypto {

class hmac_drbg;

// The X25519 function: out = X25519(k, u) (RFC 7748 section 5), no checks.
void x25519_function(std::span<std::byte, 32> out, std::span<const std::byte, 32> k,
                     std::span<const std::byte, 32> u) noexcept;

class x25519 {
public:
  static constexpr std::size_t private_key_size = 32;
  static constexpr std::size_t public_key_size = 32;
  static constexpr std::size_t shared_secret_size = 32;
  using public_key_type = std::array<std::byte, public_key_size>;
  using shared_secret = secret<shared_secret_size>;

  [[nodiscard]] static std::expected<x25519, error> generate(hmac_drbg& drbg) noexcept;
  // A known private key (tests, static keys). Every 32-byte string is a valid key.
  [[nodiscard]] static x25519 from_private(std::span<const std::byte, 32> k) noexcept;

  [[nodiscard]] const public_key_type& public_key() const noexcept { return public_; }
  [[nodiscard]] std::expected<shared_secret, error>
  agree(std::span<const std::byte> peer) const noexcept;

private:
  x25519() noexcept = default;
  secret<private_key_size> private_;
  public_key_type public_{};
};

static_assert(key_exchange<x25519>);

} // namespace vtr::crypto
