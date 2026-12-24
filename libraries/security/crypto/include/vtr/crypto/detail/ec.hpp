// Key generation, ECDH (SP 800-56A 5.7.1.2) and ECDSA (FIPS 186-5 6.4) over a
// weierstrass<C, L>, with RFC 6979 nonces hedged with fresh entropy (RFC 6979 3.6), and
// the DER encoding of ECDSA signatures (RFC 5480 / X9.62 Ecdsa-Sig-Value). Templates on
// the curve (with its limb type) and the hash; the public types in ecdh.hpp and ecdsa.hpp
// instantiate them with mp::limb, the tests with both limb widths.
//
// Secrets (private keys, nonces) go only through the constant-time core. The few public
// decisions taken from secret-derived values are named with declassify: whether a random
// candidate scalar was in range (rejection sampling reveals only that a candidate was
// refused, with probability below 2^-32), and whether a computed point or signature
// component was zero (probability about 2^-256).
#pragma once

#include <array>
#include <cstddef>
#include <expected>
#include <span>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/detail/declassify.hpp>
#include <vtr/crypto/detail/generator_comb.hpp>
#include <vtr/crypto/detail/weierstrass.hpp>
#include <vtr/crypto/error.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/hmac_drbg.hpp>

namespace vtr::crypto::detail {

// The bound of the rejection loops: each retry happens with probability below 2^-32, so
// reaching it means a broken generator, reported as error::retries_exhausted.
inline constexpr int ec_max_retries = 64;

// All ones when 0 < k < n.
template <class W>
auto scalar_ok_mask(const typename W::fe& k) noexcept {
  return ~mp::zero_mask(k.data(), W::N) & mp::less_mask(k.data(), W::n.m.data(), W::N);
}

// True when the big-endian scalar d satisfies 0 < d < n; the answer is public.
template <class W>
[[nodiscard]] bool scalar_in_range(const std::byte* d) noexcept {
  typename W::fe k;
  mp::from_be(k.data(), W::N, d, W::bytes);
  bool r = scalar_ok_mask<W>(k) != 0;
  declassify(r);
  wipe_object(k);
  return r;
}

// pub = d G, encoded uncompressed (1 + 2 bytes). d must be in range.
template <class W>
void public_from_private(std::byte* pub, const std::byte* d) noexcept {
  typename W::fe k;
  mp::from_be(k.data(), W::N, d, W::bytes);
  typename W::point Q;
  generator_mul<W>(Q, k);
  W::encode(pub, Q);
  declassify_bytes(pub, 1 + 2 * W::bytes); // a public key is public
  wipe_object(k);
  wipe_object(Q);
}

// A uniformly random scalar in [1, n-1] (FIPS 186-5 A.2.2, rejection sampling). Drbg is
// hmac_drbg (a template so the tests can script the candidates).
template <class W, class Drbg>
[[nodiscard]] std::expected<void, error> random_scalar(Drbg& drbg, std::byte* out) noexcept {
  for (int i = 0; i < ec_max_retries; ++i) {
    if (!drbg.generate(std::span(out, W::bytes)))
      return std::unexpected(error::entropy_failure);
    if (scalar_in_range<W>(out))
      return {};
  }
  return std::unexpected(error::retries_exhausted);
}

// The x-coordinate of d Q for a peer's encoded point (SP 800-56A 5.7.1.2, after the full
// public-key validation of 5.6.2.3.3; the curves have cofactor 1). d must be in range.
template <class W>
[[nodiscard]] std::expected<void, error> ecdh_x(std::byte* out, const std::byte* d,
                                                std::span<const std::byte> peer) noexcept {
  typename W::point Q;
  if (!W::decode(Q, peer))
    return std::unexpected(error::invalid_public_key);
  typename W::fe k;
  mp::from_be(k.data(), W::N, d, W::bytes);
  typename W::point S;
  W::scalar_mul(S, k, Q);
  wipe_object(k);
  bool inf = W::infinity_mask(S) != 0;
  declassify(inf);
  if (inf) // impossible for a validated peer point and a key in range; checked anyway
    return std::unexpected(error::zero_shared_secret);
  typename W::fe x, y;
  W::to_affine(x, y, S);
  mp::to_be(out, W::bytes, x.data(), W::N);
  wipe_object(x);
  wipe_object(y);
  wipe_object(S);
  return {};
}

// bits2int(h) mod n (RFC 6979 2.3.2, 2.3.4; FIPS 186-5 6.4.1 step 4): the leftmost qlen
// bits of the digest (the curves' qlen is a multiple of 8), reduced.
template <class W>
typename W::fe digest_scalar(std::span<const std::byte> digest) noexcept {
  typename W::fe e;
  const std::size_t take = digest.size() < W::bytes ? digest.size() : W::bytes;
  mp::from_be(e.data(), W::N, digest.data(), take);
  mp::reduce(e.data(), e.data(), W::n);
  return e;
}

// ECDSA signature generation over a digest, with the nonce of RFC 6979 3.2 hedged as in
// 3.6 by `extra` (fresh DRBG output; empty gives RFC 6979's deterministic nonce, which
// the tests check against the RFC's appendix A.2). d must be in range. Writes r || s.
template <class W, class H>
[[nodiscard]] std::expected<void, error>
ecdsa_sign_digest(std::byte* out, const std::byte* d, std::span<const std::byte> digest,
                  std::span<const std::byte> extra) noexcept {
  constexpr std::size_t qb = W::bytes;
  using fe = typename W::fe;
  const fe e = digest_scalar<W>(digest);
  std::byte h1[qb]; // bits2octets(h1)
  mp::to_be(h1, qb, e.data(), W::N);
  std::array<std::byte, H::digest_size> K{}, V{};
  V.fill(std::byte{1});
  constexpr std::byte step[2] = {std::byte{0}, std::byte{1}};
  for (std::size_t i = 0; i < 2; ++i) { // RFC 6979 3.2 d to g
    hmac<H> m(K);
    m.update(V);
    m.update(std::span(step + i, 1));
    m.update(std::span(d, qb));
    m.update(h1);
    m.update(extra);
    assign_secret(K, m.finish());
    assign_secret(V, hmac<H>::mac(K, V));
  }
  fe xm, em;
  mp::from_be(xm.data(), W::N, d, qb);
  mp::to_mont(xm.data(), xm.data(), W::n);
  mp::to_mont(em.data(), e.data(), W::n);
  std::expected<void, error> result = std::unexpected(error::retries_exhausted);
  for (int attempt = 0; attempt < ec_max_retries; ++attempt) {
    std::byte T[qb + H::digest_size];
    for (std::size_t t = 0; t < qb; t += H::digest_size) { // RFC 6979 3.2 h.2
      assign_secret(V, hmac<H>::mac(K, V));
      for (std::size_t i = 0; i < H::digest_size; ++i)
        T[t + i] = V[i];
    }
    fe k;
    mp::from_be(k.data(), W::N, T, qb);
    wipe(T);
    bool in_range = scalar_ok_mask<W>(k) != 0;
    declassify(in_range);
    if (in_range) {
      typename W::point R;
      generator_mul<W>(R, k);
      fe rx, ry, r, s;
      W::to_affine(rx, ry, R);
      mp::reduce(r.data(), rx.data(), W::n); // r = x(kG) mod n
      fe km, t;
      mp::to_mont(km.data(), k.data(), W::n);
      mp::mont_inv_prime(km.data(), km.data(), W::n); // k^-1
      mp::to_mont(t.data(), r.data(), W::n);
      mp::mont_mul(t.data(), t.data(), xm.data(), W::n); // r d
      mp::mod_add(t.data(), t.data(), em.data(), W::n);  // e + r d
      mp::mont_mul(s.data(), km.data(), t.data(), W::n); // k^-1 (e + r d)
      mp::from_mont(s.data(), s.data(), W::n);
      bool zero = (mp::zero_mask(r.data(), W::N) | mp::zero_mask(s.data(), W::N)) != 0;
      declassify(zero);
      wipe_object(k);
      wipe_object(km);
      wipe_object(t);
      wipe_object(R);
      wipe_object(rx);
      wipe_object(ry);
      if (!zero) {
        mp::to_be(out, qb, r.data(), W::N);
        mp::to_be(out + qb, qb, s.data(), W::N);
        declassify_bytes(out, 2 * qb); // the signature is public
        result = {};
        break;
      }
    }
    wipe_object(k);
    hmac<H> m(K); // RFC 6979 3.2 h.3
    m.update(V);
    m.update(std::span(step, 1));
    assign_secret(K, m.finish());
    assign_secret(V, hmac<H>::mac(K, V));
  }
  wipe(K);
  wipe(V);
  wipe(h1);
  wipe_object(xm);
  return result;
}

// ECDSA verification over a digest (FIPS 186-5 6.5.2) of r || s given as big-endian
// byte strings of the curve's size. Public input: may branch.
template <class W>
[[nodiscard]] bool ecdsa_verify_digest(const typename W::point& Q,
                                       std::span<const std::byte> digest, const std::byte* rb,
                                       const std::byte* sb) noexcept {
  using fe = typename W::fe;
  fe r, s;
  mp::from_be(r.data(), W::N, rb, W::bytes);
  mp::from_be(s.data(), W::N, sb, W::bytes);
  if (!scalar_ok_mask<W>(r) || !scalar_ok_mask<W>(s)) // r, s in [1, n-1]
    return false;
  const fe e = digest_scalar<W>(digest);
  fe w, u1, u2;
  mp::to_mont(w.data(), s.data(), W::n);
  mp::mont_inv_prime(w.data(), w.data(), W::n);      // s^-1, Montgomery form
  mp::mont_mul(u1.data(), w.data(), e.data(), W::n); // e s^-1, plain
  mp::mont_mul(u2.data(), w.data(), r.data(), W::n); // r s^-1, plain
  typename W::point P1, P2;
  W::scalar_mul(P1, u1, W::generator());
  W::scalar_mul(P2, u2, Q);
  W::add(P1, P1, P2);
  if (W::infinity_mask(P1))
    return false;
  fe x, y, v;
  W::to_affine(x, y, P1);
  mp::reduce(v.data(), x.data(), W::n);
  return mp::equal_mask(v.data(), r.data(), W::N) != 0;
}

// The largest DER Ecdsa-Sig-Value for the curve: SEQUENCE of two INTEGERs, each with a
// possible leading zero (short-form lengths: below 128 bytes for P-256 and P-384).
template <class W>
inline constexpr std::size_t der_max = 2 + 2 * (2 + W::bytes + 1);

// r || s as DER; returns the length.
template <class W>
std::size_t der_encode(std::byte* out, const std::byte* raw) noexcept {
  std::size_t at = 2;
  for (int i = 0; i < 2; ++i) {
    const std::byte* v = raw + i * W::bytes;
    std::size_t skip = 0;
    while (skip + 1 < W::bytes && v[skip] == std::byte{0})
      ++skip;
    const bool pad = (static_cast<unsigned>(v[skip]) & 0x80) != 0;
    const std::size_t len = W::bytes - skip + (pad ? 1 : 0);
    out[at++] = std::byte{0x02};
    out[at++] = static_cast<std::byte>(len);
    if (pad)
      out[at++] = std::byte{0};
    for (std::size_t j = skip; j < W::bytes; ++j)
      out[at++] = v[j];
  }
  out[0] = std::byte{0x30};
  out[1] = static_cast<std::byte>(at - 2);
  return at;
}

// Strict DER (X.690 10): SEQUENCE { INTEGER r, INTEGER s } with definite short-form
// lengths, minimal positive integers that fit the curve, nothing after. Writes r || s.
template <class W>
[[nodiscard]] bool der_decode(std::byte* raw, std::span<const std::byte> der) noexcept {
  if (der.size() < 2 || der[0] != std::byte{0x30})
    return false;
  const std::size_t seq = static_cast<std::size_t>(der[1]);
  if (seq >= 0x80 || seq + 2 != der.size())
    return false; // long form is never minimal below 128 bytes
  std::size_t at = 2;
  for (int i = 0; i < 2; ++i) {
    if (at + 2 > der.size() || der[at] != std::byte{0x02})
      return false;
    const std::size_t len = static_cast<std::size_t>(der[at + 1]);
    at += 2;
    if (len == 0 || len >= 0x80 || at + len > der.size())
      return false;
    const std::byte* v = der.data() + at;
    if ((static_cast<unsigned>(v[0]) & 0x80) != 0)
      return false; // negative
    if (len > 1 && v[0] == std::byte{0} && (static_cast<unsigned>(v[1]) & 0x80) == 0)
      return false; // not minimal
    std::size_t skip = 0;
    while (skip < len && v[skip] == std::byte{0})
      ++skip;
    if (len - skip > W::bytes)
      return false;
    std::byte* dst = raw + i * W::bytes;
    for (std::size_t j = 0; j < W::bytes; ++j)
      dst[j] = std::byte{0};
    for (std::size_t j = skip; j < len; ++j)
      dst[W::bytes - (len - j)] = v[j];
    at += len;
  }
  return at == der.size();
}

} // namespace vtr::crypto::detail
