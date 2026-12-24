// Ed25519 key expansion, signing and verification (RFC 8032 5.1.5 to 5.1.7) over
// curve25519<L>, templated on the limb type (the tests run both widths).
#pragma once

#include <cstddef>
#include <span>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/detail/curve25519.hpp>
#include <vtr/crypto/sha2.hpp>

namespace vtr::crypto::detail {

// RFC 8032 5.1.5: the clamped scalar s, the prefix and the public key A = [s]B.
template <class L = mp::limb>
void ed25519_expand(std::byte scalar[32], std::byte prefix[32], std::byte pub[32],
                    const std::byte seed[32]) noexcept {
  using C = curve25519<L>;
  auto h = sha512::hash(std::span(seed, 32));
  h[0] &= std::byte{248};
  h[31] &= std::byte{127};
  h[31] |= std::byte{64};
  for (int i = 0; i < 32; ++i) {
    scalar[i] = h[i];
    prefix[i] = h[32 + i];
  }
  typename C::fe s;
  mp::from_le(s.data(), C::N, scalar, 32);
  typename C::point A;
  C::scalar_mul(A, s, C::base());
  C::encode(pub, A);
  wipe(h);
  wipe_object(s);
  wipe_object(A);
}

// RFC 8032 5.1.6. Writes R || S.
template <class L = mp::limb>
void ed25519_sign(std::byte sig[64], const std::byte scalar[32], const std::byte prefix[32],
                  const std::byte pub[32], std::span<const std::byte> message) noexcept {
  using C = curve25519<L>;
  sha512 hr;
  hr.update(std::span(prefix, 32));
  hr.update(message);
  auto rh = hr.finish();
  typename C::fe r;
  C::reduce_wide(r, rh.data());
  typename C::point R;
  C::scalar_mul(R, r, C::base());
  C::encode(sig, R);
  sha512 hk;
  hk.update(std::span(sig, 32));
  hk.update(std::span(pub, 32));
  hk.update(message);
  const auto kh = hk.finish();
  typename C::fe k, s, S;
  C::reduce_wide(k, kh.data());
  mp::from_le(s.data(), C::N, scalar, 32);
  C::mul_add(S, r, k, s); // S = r + k s mod L
  mp::to_le(sig + 32, 32, S.data(), C::N);
  wipe(rh);
  wipe_object(r);
  wipe_object(s);
  wipe_object(R);
}

// RFC 8032 5.1.7 with the cofactorless check and no small-order A (see ed25519.hpp). Public
// input: branches.
template <class L = mp::limb>
[[nodiscard]] bool ed25519_verify(const std::byte pub[32], std::span<const std::byte> message,
                                  const std::byte sig[64]) noexcept {
  using C = curve25519<L>;
  typename C::point A, R;
  if (!C::decode(A, pub) || !C::decode(R, sig))
    return false;
  if (C::small_order(A))
    return false;
  typename C::fe S;
  mp::from_le(S.data(), C::N, sig + 32, 32);
  if (!mp::less_mask(S.data(), C::l.m.data(), C::N))
    return false;
  sha512 hk;
  hk.update(std::span(sig, 32));
  hk.update(std::span(pub, 32));
  hk.update(message);
  const auto kh = hk.finish();
  typename C::fe k;
  C::reduce_wide(k, kh.data());
  typename C::point sb, ka;
  C::scalar_mul(sb, S, C::base());
  C::negate(A, A);
  C::scalar_mul(ka, k, A);
  C::add(sb, sb, ka); // [S]B - [k]A
  std::byte check[32];
  C::encode(check, sb);
  return equal(std::span<const std::byte>(check), std::span(sig, 32));
}

} // namespace vtr::crypto::detail
