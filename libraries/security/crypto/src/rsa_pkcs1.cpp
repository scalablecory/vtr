// RSASSA-PKCS1-v1_5 verification. See rsa.hpp; the arithmetic is detail/rsa.hpp.
#include <vtr/crypto/detail/rsa.hpp>
#include <vtr/crypto/rsa.hpp>

namespace vtr::crypto {

template <hash H>
bool rsa_pkcs1<H>::verify_digest(const public_key& key, std::span<const std::byte> digest,
                                 std::span<const std::byte> sig) noexcept {
  return detail::rsa_pkcs1_verify_digest<H>(key.modulus, key.exponent, digest, sig);
}

template <hash H>
bool rsa_pkcs1<H>::verify(const public_key& key, std::span<const std::byte> message,
                          std::span<const std::byte> sig) noexcept {
  return verify_digest(key, H::hash(message), sig);
}

template struct rsa_pkcs1<sha256>;
template struct rsa_pkcs1<sha384>;
template struct rsa_pkcs1<sha512>;

} // namespace vtr::crypto
