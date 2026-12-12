// Ed25519 (RFC 8032 5.1). See ed25519.hpp; the arithmetic is detail/curve25519.hpp.
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/detail/declassify.hpp>
#include <vtr/crypto/detail/ed25519.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/hmac_drbg.hpp>

namespace vtr::crypto {

ed25519::signer ed25519::signer::from_seed(std::span<const std::byte, seed_size> seed) noexcept {
  signer s;
  detail::ed25519_expand<>(s.scalar_.data(), s.prefix_.data(), s.public_.data(), seed.data());
  detail::declassify(s.public_);
  return s;
}

std::expected<ed25519::signer, error> ed25519::signer::generate(hmac_drbg& drbg) noexcept {
  secret<seed_size> seed;
  if (!drbg.generate(seed.view()))
    return std::unexpected(error::entropy_failure);
  return from_seed(seed.view());
}

ed25519::signature ed25519::signer::sign(std::span<const std::byte> message) const noexcept {
  signature sig;
  detail::ed25519_sign<>(sig.data(), scalar_.data(), prefix_.data(), public_.data(), message);
  detail::declassify(sig);
  return sig;
}

bool ed25519::verify(public_key key, std::span<const std::byte> message,
                     std::span<const std::byte> sig) noexcept {
  if (key.size() != public_key_size || sig.size() != signature_size)
    return false;
  return detail::ed25519_verify<>(key.data(), message, sig.data());
}

} // namespace vtr::crypto
