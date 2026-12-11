// RSASSA-PSS verification. See rsa.hpp; the arithmetic is detail/rsa.hpp.
#include <vtr/crypto/detail/rsa.hpp>
#include <vtr/crypto/rsa.hpp>

namespace vtr::crypto {

template <hash H>
bool rsa_pss<H>::verify_digest(const public_key& key, std::span<const std::byte> digest,
                               std::span<const std::byte> sig, std::size_t salt_length) noexcept {
  return detail::rsa_pss_verify_digest<H>(key.modulus, key.exponent, digest, sig, salt_length);
}

template <hash H>
bool rsa_pss<H>::verify(const public_key& key, std::span<const std::byte> message,
                        std::span<const std::byte> sig) noexcept {
  return verify_digest(key, H::hash(message), sig, H::digest_size);
}

template struct rsa_pss<sha256>;
template struct rsa_pss<sha384>;
template struct rsa_pss<sha512>;

} // namespace vtr::crypto
