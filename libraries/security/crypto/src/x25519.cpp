// X25519 (RFC 7748). See x25519.hpp; the arithmetic is detail/curve25519.hpp.
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/detail/curve25519.hpp>
#include <vtr/crypto/detail/declassify.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/x25519.hpp>

namespace vtr::crypto {

namespace {
constexpr std::byte base_point[32] = {std::byte{9}};
} // namespace

void x25519_function(std::span<std::byte, 32> out, std::span<const std::byte, 32> k,
                     std::span<const std::byte, 32> u) noexcept {
  detail::curve25519<>::x25519(out.data(), k.data(), u.data());
}

x25519 x25519::from_private(std::span<const std::byte, 32> k) noexcept {
  x25519 r;
  r.private_ = secret<32>(k);
  detail::curve25519<>::x25519(r.public_.data(), k.data(), base_point);
  // The public key is public.
  detail::declassify(r.public_);
  return r;
}

std::expected<x25519, error> x25519::generate(hmac_drbg& drbg) noexcept {
  secret<32> k;
  if (!drbg.generate(k.view()))
    return std::unexpected(error::entropy_failure);
  return from_private(k.view());
}

std::expected<x25519::shared_secret, error>
x25519::agree(std::span<const std::byte> peer) const noexcept {
  if (peer.size() != public_key_size)
    return std::unexpected(error::invalid_public_key);
  shared_secret s;
  detail::curve25519<>::x25519(s.data(), private_.data(), peer.data());
  // The all-zero check (RFC 7748 6.1): constant time; only its result is public.
  const std::byte zero[32] = {};
  bool is_zero = equal(s.view(), zero);
  detail::declassify(is_zero);
  if (is_zero)
    return std::unexpected(error::zero_shared_secret);
  return s;
}

} // namespace vtr::crypto
