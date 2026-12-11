// ECDH on P-256 and P-384 (SP 800-56A 5.7.1.2, FIPS 186-5 curves) as TLS 1.3 key-exchange
// shares (crypto::key_exchange; RFC 8446 4.2.8.2: uncompressed points, the shared secret
// is the x-coordinate).
//
// `agree` validates the peer's point fully (SP 800-56A 5.6.2.3.3: the 0x04 prefix and
// length, both coordinates below p, the curve equation; the point at infinity has no such
// encoding) and refuses anything else with error::invalid_public_key. Compressed points
// are not accepted (RFC 8446 4.2.8.2 allows only the uncompressed form). Private keys are
// uniform in [1, n-1] (FIPS 186-5 A.2.2). Constant time in the private key.
//
// One translation unit per curve (src/ecdh_p256.cpp, src/ecdh_p384.cpp): a composition
// that names only one links only that curve.
#pragma once

#include <array>
#include <cstddef>
#include <expected>
#include <span>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/detail/weierstrass.hpp>
#include <vtr/crypto/error.hpp>
#include <vtr/crypto/secret.hpp>

namespace vtr::crypto {

class hmac_drbg;

template <class Curve>
class ecdh {
public:
  static constexpr std::size_t scalar_size = Curve::bits / 8;
  static constexpr std::size_t private_key_size = scalar_size;
  static constexpr std::size_t public_key_size = 1 + 2 * scalar_size;
  static constexpr std::size_t shared_secret_size = scalar_size;
  using public_key_type = std::array<std::byte, public_key_size>;
  using shared_secret = secret<shared_secret_size>;

  [[nodiscard]] static std::expected<ecdh, error> generate(hmac_drbg& drbg) noexcept;
  // A known private key, big-endian: error::invalid_private_key unless 0 < d < n.
  [[nodiscard]] static std::expected<ecdh, error>
  from_private(std::span<const std::byte, private_key_size> d) noexcept;

  [[nodiscard]] const public_key_type& public_key() const noexcept { return public_; }
  [[nodiscard]] std::expected<shared_secret, error>
  agree(std::span<const std::byte> peer) const noexcept;

private:
  ecdh() noexcept = default;
  secret<private_key_size> private_;
  public_key_type public_{};
};

extern template class ecdh<detail::p256_params>;
extern template class ecdh<detail::p384_params>;
using ecdh_p256 = ecdh<detail::p256_params>;
using ecdh_p384 = ecdh<detail::p384_params>;

static_assert(key_exchange<ecdh_p256>);
static_assert(key_exchange<ecdh_p384>);

} // namespace vtr::crypto
