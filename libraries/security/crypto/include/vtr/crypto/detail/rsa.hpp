// RSA signature verification (RFC 8017): the public operation RSAVP1 on the
// multiprecision core, EMSA-PKCS1-v1_5 by re-encoding and comparing (8.2.2: no parsing
// of the recovered block), and EMSA-PSS-VERIFY (9.1.2) with MGF1. Templates on the hash
// and the limb type (the tests run both widths). Public data only: variable time.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/detail/mp.hpp>
#include <vtr/crypto/sha2.hpp>

namespace vtr::crypto::detail {

inline constexpr std::size_t rsa_min_bits = 2048;
inline constexpr std::size_t rsa_max_bits = 4096;
inline constexpr std::size_t rsa_max_bytes = rsa_max_bits / 8;

inline std::span<const std::byte> strip_zeros(std::span<const std::byte> v) noexcept {
  std::size_t z = 0;
  while (z < v.size() && v[z] == std::byte{0})
    ++z;
  return v.subspan(z);
}

// RSAVP1 (RFC 8017 5.2.2) into em (k bytes, k the modulus length in bytes; mod_bits its
// length in bits). False when the key is outside what is supported (a modulus of 2048 to
// 4096 bits, odd; an odd exponent of 3 to 2^64 - 1) or the signature is not k bytes or not
// below the modulus (RFC 8017 8.2.2 step 1, 5.2.2 step 1).
template <class L = mp::limb>
[[nodiscard]] bool rsa_public_op(std::byte* em, std::size_t& k, std::size_t& mod_bits,
                                 std::span<const std::byte> modulus,
                                 std::span<const std::byte> exponent,
                                 std::span<const std::byte> sig) noexcept {
  constexpr std::size_t max_limbs = mp::limbs_for<L>(rsa_max_bits);
  constexpr std::size_t e_limbs = 8 / sizeof(L);
  modulus = strip_zeros(modulus);
  exponent = strip_zeros(exponent);
  if (modulus.empty() || modulus.size() > rsa_max_bytes || exponent.empty() || exponent.size() > 8)
    return false;
  k = modulus.size();
  const unsigned top = static_cast<unsigned>(modulus[0]);
  mod_bits = 8 * (k - 1) + static_cast<std::size_t>(32 - __builtin_clz(top));
  if (mod_bits < rsa_min_bits || mod_bits > rsa_max_bits ||
      (static_cast<unsigned>(modulus[k - 1]) & 1) == 0)
    return false;
  std::array<L, e_limbs> e{};
  mp::from_be(e.data(), e_limbs, exponent.data(), exponent.size());
  const std::size_t e_bits = mp::bit_length(e.data(), e_limbs);
  if ((e[0] & 1) == 0 || e_bits < 2) // even, or 1
    return false;
  if (sig.size() != k)
    return false;
  const std::size_t n = mp::limbs_for<L>(mod_bits);
  std::array<L, max_limbs> m{}, s{};
  mp::from_be(m.data(), n, modulus.data(), k);
  mp::from_be(s.data(), n, sig.data(), k);
  if (!mp::less_mask(s.data(), m.data(), n))
    return false;
  const auto md = mp::make_modulus<L, max_limbs>(m.data(), n);
  mp::to_mont(s.data(), s.data(), md);
  mp::mont_pow(s.data(), s.data(), e, e_bits, md);
  mp::from_mont(s.data(), s.data(), md);
  mp::to_be(em, k, s.data(), n);
  return true;
}

// The DER DigestInfo prefixes (RFC 8017 9.2 note 1), with the NULL parameters.
template <class H>
struct digest_info;
template <>
struct digest_info<sha256> {
  static constexpr std::uint8_t prefix[] = {0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60,
                                            0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02,
                                            0x01, 0x05, 0x00, 0x04, 0x20};
};
template <>
struct digest_info<sha384> {
  static constexpr std::uint8_t prefix[] = {0x30, 0x41, 0x30, 0x0d, 0x06, 0x09, 0x60,
                                            0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02,
                                            0x02, 0x05, 0x00, 0x04, 0x30};
};
template <>
struct digest_info<sha512> {
  static constexpr std::uint8_t prefix[] = {0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60,
                                            0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02,
                                            0x03, 0x05, 0x00, 0x04, 0x40};
};

// RSASSA-PKCS1-v1_5-VERIFY (RFC 8017 8.2.2) of a digest: the expected encoding
// 0x00 0x01 PS 0x00 DigestInfo (9.2) is built and compared whole.
template <class H, class L = mp::limb>
[[nodiscard]] bool rsa_pkcs1_verify_digest(std::span<const std::byte> modulus,
                                           std::span<const std::byte> exponent,
                                           std::span<const std::byte> digest,
                                           std::span<const std::byte> sig) noexcept {
  constexpr auto& prefix = digest_info<H>::prefix;
  constexpr std::size_t t_len = sizeof prefix + H::digest_size;
  if (digest.size() != H::digest_size)
    return false;
  std::byte em[rsa_max_bytes], expect[rsa_max_bytes];
  std::size_t k = 0, bits = 0;
  if (!rsa_public_op<L>(em, k, bits, modulus, exponent, sig) || k < t_len + 11)
    return false;
  expect[0] = std::byte{0};
  expect[1] = std::byte{1};
  const std::size_t ps_end = k - t_len - 1;
  for (std::size_t i = 2; i < ps_end; ++i)
    expect[i] = std::byte{0xff};
  expect[ps_end] = std::byte{0};
  for (std::size_t i = 0; i < sizeof prefix; ++i)
    expect[ps_end + 1 + i] = static_cast<std::byte>(prefix[i]);
  for (std::size_t i = 0; i < H::digest_size; ++i)
    expect[ps_end + 1 + sizeof prefix + i] = digest[i];
  return equal(std::span<const std::byte>(em, k), std::span<const std::byte>(expect, k));
}

// MGF1 (RFC 8017 B.2.1): XORs the mask of `seed` into out.
template <class H>
void mgf1_xor(std::span<std::byte> out, std::span<const std::byte> seed) noexcept {
  for (std::uint32_t c = 0, done = 0; done < out.size(); ++c) {
    H h;
    h.update(seed);
    std::byte counter[4];
    store_be32(counter, c);
    h.update(counter);
    const auto block = h.finish();
    for (std::size_t i = 0; i < block.size() && done < out.size(); ++i, ++done)
      out[done] ^= block[i];
  }
}

// RSASSA-PSS-VERIFY (RFC 8017 8.1.2 with EMSA-PSS-VERIFY, 9.1.2) of a digest, MGF1 with
// the same hash, for the given salt length.
template <class H, class L = mp::limb>
[[nodiscard]] bool
rsa_pss_verify_digest(std::span<const std::byte> modulus, std::span<const std::byte> exponent,
                      std::span<const std::byte> digest, std::span<const std::byte> sig,
                      std::size_t salt_len) noexcept {
  constexpr std::size_t h_len = H::digest_size;
  if (digest.size() != h_len)
    return false;
  std::byte full[rsa_max_bytes];
  std::size_t k = 0, mod_bits = 0;
  if (!rsa_public_op<L>(full, k, mod_bits, modulus, exponent, sig))
    return false;
  const std::size_t em_bits = mod_bits - 1;
  const std::size_t em_len = (em_bits + 7) / 8;
  // I2OSP(m, emLen) (8.1.2 step 2c): a k-byte m must have a zero top byte when emLen < k.
  if (em_len < k && full[0] != std::byte{0})
    return false;
  std::byte* em = full + (k - em_len);
  // 9.1.2 step 3, written so that a salt length near SIZE_MAX cannot wrap the sum.
  if (em_len < h_len + 2 || salt_len > em_len - h_len - 2 || em[em_len - 1] != std::byte{0xbc})
    return false;
  const std::size_t db_len = em_len - h_len - 1;
  std::byte* db = em;
  const std::byte* hash = em + db_len;
  const unsigned top_mask = 0xffu >> (8 * em_len - em_bits);
  if ((static_cast<unsigned>(db[0]) & ~top_mask) != 0)
    return false;
  mgf1_xor<H>(std::span(db, db_len), std::span(hash, h_len));
  db[0] = static_cast<std::byte>(static_cast<unsigned>(db[0]) & top_mask);
  const std::size_t ps_len = db_len - salt_len - 1;
  for (std::size_t i = 0; i < ps_len; ++i)
    if (db[i] != std::byte{0})
      return false;
  if (db[ps_len] != std::byte{1})
    return false;
  H h;
  const std::byte zeros[8] = {};
  h.update(zeros);
  h.update(digest);
  h.update(std::span<const std::byte>(db + ps_len + 1, salt_len));
  const auto expect = h.finish();
  return equal(expect, std::span(hash, h_len));
}

} // namespace vtr::crypto::detail
