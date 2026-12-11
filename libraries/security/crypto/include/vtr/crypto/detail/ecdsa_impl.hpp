// The member definitions of crypto::ecdsa, included by one source file per scheme.
#pragma once

#include <vtr/crypto/detail/ec.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/hmac_drbg.hpp>

namespace vtr::crypto {

template <class Curve, hash H>
bool ecdsa<Curve, H>::verify_raw(public_key key, std::span<const std::byte> message,
                                 std::span<const std::byte> raw) noexcept {
  using W = detail::weierstrass<Curve>;
  typename W::point Q;
  if (raw.size() != raw_signature_size || !W::decode(Q, key))
    return false;
  return detail::ecdsa_verify_digest<W>(Q, H::hash(message), raw.data(), raw.data() + scalar_size);
}

template <class Curve, hash H>
bool ecdsa<Curve, H>::verify_digest(public_key key, std::span<const std::byte> digest,
                                    std::span<const std::byte> der) noexcept {
  using W = detail::weierstrass<Curve>;
  typename W::point Q;
  raw_signature raw;
  if (!detail::der_decode<W>(raw.data(), der) || !W::decode(Q, key))
    return false;
  return detail::ecdsa_verify_digest<W>(Q, digest, raw.data(), raw.data() + scalar_size);
}

template <class Curve, hash H>
bool ecdsa<Curve, H>::verify(public_key key, std::span<const std::byte> message,
                             std::span<const std::byte> der) noexcept {
  return verify_digest(key, H::hash(message), der);
}

template <class Curve, hash H>
std::expected<typename ecdsa<Curve, H>::signer, error>
ecdsa<Curve, H>::signer::from_private(std::span<const std::byte, scalar_size> d) noexcept {
  using W = detail::weierstrass<Curve>;
  if (!detail::scalar_in_range<W>(d.data()))
    return std::unexpected(error::invalid_private_key);
  signer s;
  s.private_ = secret<scalar_size>(d);
  detail::public_from_private<W>(s.public_.data(), d.data());
  return s;
}

template <class Curve, hash H>
std::expected<typename ecdsa<Curve, H>::signer, error>
ecdsa<Curve, H>::signer::generate(hmac_drbg& drbg) noexcept {
  using W = detail::weierstrass<Curve>;
  secret<scalar_size> d;
  if (auto ok = detail::random_scalar<W>(drbg, d.data()); !ok)
    return std::unexpected(ok.error());
  signer s;
  s.private_ = d;
  detail::public_from_private<W>(s.public_.data(), d.data());
  return s;
}

template <class Curve, hash H>
std::expected<typename ecdsa<Curve, H>::raw_signature, error>
ecdsa<Curve, H>::signer::sign_raw(hmac_drbg& drbg,
                                  std::span<const std::byte> message) const noexcept {
  secret<scalar_size> extra; // RFC 6979 3.6's k'
  if (!drbg.generate(extra.view()))
    return std::unexpected(error::entropy_failure);
  raw_signature out;
  auto digest = H::hash(message);
  if (auto ok = detail::ecdsa_sign_digest<detail::weierstrass<Curve>, H>(
          out.data(), private_.data(), digest, extra.view());
      !ok)
    return std::unexpected(ok.error());
  return out;
}

template <class Curve, hash H>
std::expected<typename ecdsa<Curve, H>::signature, error>
ecdsa<Curve, H>::signer::sign(hmac_drbg& drbg, std::span<const std::byte> message) const noexcept {
  auto raw = sign_raw(drbg, message);
  if (!raw)
    return std::unexpected(raw.error());
  signature s;
  s.size = detail::der_encode<detail::weierstrass<Curve>>(s.bytes.data(), raw->data());
  return s;
}

} // namespace vtr::crypto
