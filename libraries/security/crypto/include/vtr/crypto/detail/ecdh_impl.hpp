// The member definitions of crypto::ecdh, included by one source file per curve.
#pragma once

#include <vtr/crypto/detail/ec.hpp>
#include <vtr/crypto/ecdh.hpp>
#include <vtr/crypto/hmac_drbg.hpp>

namespace vtr::crypto {

template <class Curve>
std::expected<ecdh<Curve>, error>
ecdh<Curve>::from_private(std::span<const std::byte, private_key_size> d) noexcept {
  using W = detail::weierstrass<Curve>;
  if (!detail::scalar_in_range<W>(d.data()))
    return std::unexpected(error::invalid_private_key);
  ecdh r;
  r.private_ = secret<private_key_size>(d);
  detail::public_from_private<W>(r.public_.data(), d.data());
  return r;
}

template <class Curve>
std::expected<ecdh<Curve>, error> ecdh<Curve>::generate(hmac_drbg& drbg) noexcept {
  using W = detail::weierstrass<Curve>;
  secret<private_key_size> d;
  if (auto ok = detail::random_scalar<W>(drbg, d.data()); !ok)
    return std::unexpected(ok.error());
  ecdh r;
  r.private_ = d;
  detail::public_from_private<W>(r.public_.data(), d.data());
  return r;
}

template <class Curve>
std::expected<typename ecdh<Curve>::shared_secret, error>
ecdh<Curve>::agree(std::span<const std::byte> peer) const noexcept {
  shared_secret s;
  if (auto ok = detail::ecdh_x<detail::weierstrass<Curve>>(s.data(), private_.data(), peer); !ok)
    return std::unexpected(ok.error());
  return s;
}

} // namespace vtr::crypto
