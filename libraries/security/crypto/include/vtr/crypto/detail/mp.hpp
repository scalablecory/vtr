// The constant-time multiprecision core (decision 0045): fixed-size unsigned integers as
// little-endian arrays of limbs, and Montgomery arithmetic modulo an odd modulus. Every
// public-key algorithm in the library is built on it: the P-256 and P-384 fields and
// scalars, the 2^255 - 19 field, the Ed25519 scalar field, and RSA's public operation.
//
// The limb type is a template parameter: 64-bit limbs with an `unsigned __int128` product
// where the compiler has one, 32-bit limbs with a 64-bit product elsewhere (Cortex-M,
// RV32). `mp::limb` is the build's choice; the tests instantiate both widths on the host.
//
// Constant time: no function here branches on, or indexes memory by, a limb's value. The
// loops run over limb counts and bit positions, which are public. Selection is by masks
// (all ones or zero). Integer multiplication is assumed constant time (see the README's
// hazards). Nothing divides. Exponents passed to `pow` are public (an inverse by Fermat's
// little theorem, a square root, an RSA public exponent): the exponent's bits steer the
// square-and-multiply, the base's value does not.
//
// Everything is constexpr, so the curve constants (R^2 mod p, b in Montgomery form) are
// computed at compile time from the published hex values.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/crypto/bytes.hpp>

namespace vtr::crypto::detail::mp {

template <class L>
struct wide_of;
template <>
struct wide_of<std::uint32_t> {
  using type = std::uint64_t;
};
#if defined(__SIZEOF_INT128__)
template <>
struct wide_of<std::uint64_t> {
  __extension__ using type = unsigned __int128; // -Wpedantic rejects the name alone
};
#endif
// 64-bit limbs where the compiler has a 128-bit product, else 32-bit ones (the 32-bit
// targets). VTR_CRYPTO_LIMB32 forces 32-bit limbs on a 64-bit host: the constant-time
// check runs that way too (crypto_ct_test_limb32).
#if defined(__SIZEOF_INT128__) && !defined(VTR_CRYPTO_LIMB32)
using limb = std::uint64_t;
#else
using limb = std::uint32_t;
#endif
template <class L>
using wide = typename wide_of<L>::type;

template <class L>
inline constexpr unsigned limb_bits = 8 * sizeof(L);
template <class L>
constexpr std::size_t limbs_for(std::size_t bits) noexcept {
  return (bits + limb_bits<L> - 1) / limb_bits<L>;
}

// 0 -> 0, 1 -> all ones. At run time the mask passes through a volatile: an optimizer
// that knows a value is 0 or all ones turns `(a & m) | (b & ~m)` into a branch or a
// conditional move on a secret (clang -O2 did, crypto_ct_test found it). Inline assembly
// would be the usual barrier, but portable libraries may not contain any (check-deps).
template <class L>
constexpr L mask_of(L bit) noexcept {
  if consteval {
    return L(0) - bit;
  } else {
    volatile L m = L(0) - bit;
    return m;
  }
}
// 1 when x != 0, else 0, without a branch: x | -x has its top bit set exactly when x != 0.
template <class L>
constexpr L nonzero_bit(L x) noexcept {
  return L(x | (L(0) - x)) >> (limb_bits<L> - 1);
}
// All ones when a == b.
template <class L>
constexpr L eq_mask(L a, L b) noexcept {
  return mask_of<L>(L(1) ^ nonzero_bit<L>(a ^ b));
}
// All ones when a[0..n) is zero.
template <class L>
constexpr L zero_mask(const L* a, std::size_t n) noexcept {
  L d = 0;
  for (std::size_t i = 0; i < n; ++i)
    d |= a[i];
  return mask_of<L>(L(1) ^ nonzero_bit<L>(d));
}
// All ones when a[0..n) == b[0..n).
template <class L>
constexpr L equal_mask(const L* a, const L* b, std::size_t n) noexcept {
  L d = 0;
  for (std::size_t i = 0; i < n; ++i)
    d |= a[i] ^ b[i];
  return mask_of<L>(L(1) ^ nonzero_bit<L>(d));
}

// r = a + b; returns the carry (0 or 1). r may alias a or b.
template <class L>
constexpr L add(L* r, const L* a, const L* b, std::size_t n) noexcept {
  L c = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const wide<L> t = wide<L>(a[i]) + b[i] + c;
    r[i] = L(t);
    c = L(t >> limb_bits<L>);
  }
  return c;
}
// r = a - b; returns the borrow (0 or 1). r may alias a or b.
template <class L>
constexpr L sub(L* r, const L* a, const L* b, std::size_t n) noexcept {
  L br = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const wide<L> t = wide<L>(a[i]) - b[i] - br;
    r[i] = L(t);
    br = L(t >> limb_bits<L>) & 1;
  }
  return br;
}
// r = mask ? a : b (mask all ones or zero). r may alias either.
template <class L>
constexpr void select(L* r, const L* a, const L* b, L mask, std::size_t n) noexcept {
  for (std::size_t i = 0; i < n; ++i)
    r[i] = (a[i] & mask) | (b[i] & ~mask);
}
// Swaps a and b when mask is all ones.
template <class L>
constexpr void cswap(L* a, L* b, L mask, std::size_t n) noexcept {
  for (std::size_t i = 0; i < n; ++i) {
    const L t = (a[i] ^ b[i]) & mask;
    a[i] ^= t;
    b[i] ^= t;
  }
}
// All ones when a < b.
template <class L>
constexpr L less_mask(const L* a, const L* b, std::size_t n) noexcept {
  L br = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const wide<L> t = wide<L>(a[i]) - b[i] - br;
    br = L(t >> limb_bits<L>) & 1;
  }
  return mask_of<L>(br);
}

// The number of significant bits of a public value (variable time).
template <class L>
constexpr std::size_t bit_length(const L* a, std::size_t n) noexcept {
  for (std::size_t i = n; i-- > 0;)
    if (a[i] != 0)
      for (unsigned b = limb_bits<L>; b-- > 0;)
        if ((a[i] >> b) & 1)
          return i * limb_bits<L> + b + 1;
  return 0;
}
template <class L>
constexpr L bit(const L* a, std::size_t i) noexcept {
  return (a[i / limb_bits<L>] >> (i % limb_bits<L>)) & 1;
}

// Big-endian bytes to limbs: r[0..n) = in[0..len) (len <= n * sizeof(L)), zero-extended.
template <class L>
constexpr void from_be(L* r, std::size_t n, const std::byte* in, std::size_t len) noexcept {
  for (std::size_t i = 0; i < n; ++i)
    r[i] = 0;
  for (std::size_t i = 0; i < len; ++i)
    r[i / sizeof(L)] |= L(static_cast<unsigned char>(in[len - 1 - i])) << (8 * (i % sizeof(L)));
}
// The low len bytes of a[0..n), big-endian.
template <class L>
constexpr void to_be(std::byte* out, std::size_t len, const L* a, std::size_t n) noexcept {
  for (std::size_t i = 0; i < len; ++i) {
    const std::size_t w = i / sizeof(L);
    out[len - 1 - i] = w < n ? static_cast<std::byte>(a[w] >> (8 * (i % sizeof(L)))) : std::byte{0};
  }
}
template <class L>
constexpr void from_le(L* r, std::size_t n, const std::byte* in, std::size_t len) noexcept {
  for (std::size_t i = 0; i < n; ++i)
    r[i] = 0;
  for (std::size_t i = 0; i < len; ++i)
    r[i / sizeof(L)] |= L(static_cast<unsigned char>(in[i])) << (8 * (i % sizeof(L)));
}
template <class L>
constexpr void to_le(std::byte* out, std::size_t len, const L* a, std::size_t n) noexcept {
  for (std::size_t i = 0; i < len; ++i) {
    const std::size_t w = i / sizeof(L);
    out[i] = w < n ? static_cast<std::byte>(a[w] >> (8 * (i % sizeof(L)))) : std::byte{0};
  }
}

// A big-endian hex constant (no prefix) as N limbs, at compile time.
template <class L, std::size_t N, std::size_t K>
constexpr std::array<L, N> from_hex(const char (&s)[K]) noexcept {
  std::array<L, N> r{};
  const std::size_t digits = K - 1;
  for (std::size_t i = 0; i < digits; ++i) {
    const char c = s[digits - 1 - i];
    const unsigned v = c >= 'a' ? unsigned(c - 'a' + 10) : unsigned(c - '0');
    r[(4 * i) / limb_bits<L>] |= L(v) << ((4 * i) % limb_bits<L>);
  }
  return r;
}

// An odd modulus m of n limbs (n <= N; RSA uses fewer than its maximum) with its
// Montgomery constants, R = 2^(w n).
template <class L, std::size_t N>
struct modulus {
  std::array<L, N> m{};
  std::size_t n = N;
  L minv = 0;             // -m^-1 mod 2^w
  std::array<L, N> one{}; // R mod m: 1 in Montgomery form
  std::array<L, N> r2{};  // R^2 mod m: converts into Montgomery form
};

// -m0^-1 mod 2^w by Newton's iteration (each step doubles the correct low bits).
template <class L>
constexpr L neg_inverse(L m0) noexcept {
  L x = 1;
  for (int i = 0; i < 7; ++i)
    x = L(x * L(L(2) - L(m0 * x)));
  return L(L(0) - x);
}

// r = a * b * R^-1 mod m (CIOS: Koc, Acar and Kaliski, "Analyzing and comparing
// Montgomery multiplication algorithms", 1996). Requires a * b < m * R (both below m, or
// one below m and the other any n-limb value); the result is fully reduced (< m). r may
// alias a or b.
template <class L, std::size_t N>
constexpr void mont_mul(L* r, const L* a, const L* b, const modulus<L, N>& md) noexcept {
  const std::size_t n = md.n;
  const L* m = md.m.data();
  L t[N + 2] = {};
  for (std::size_t i = 0; i < n; ++i) {
    L c = 0;
    for (std::size_t j = 0; j < n; ++j) {
      const wide<L> p = wide<L>(a[j]) * b[i] + t[j] + c;
      t[j] = L(p);
      c = L(p >> limb_bits<L>);
    }
    wide<L> s = wide<L>(t[n]) + c;
    t[n] = L(s);
    t[n + 1] = L(s >> limb_bits<L>);
    const L q = L(t[0] * md.minv);
    wide<L> p = wide<L>(q) * m[0] + t[0];
    c = L(p >> limb_bits<L>);
    for (std::size_t j = 1; j < n; ++j) {
      p = wide<L>(q) * m[j] + t[j] + c;
      t[j - 1] = L(p);
      c = L(p >> limb_bits<L>);
    }
    s = wide<L>(t[n]) + c;
    t[n - 1] = L(s);
    t[n] = L(t[n + 1] + L(s >> limb_bits<L>));
  }
  // t < 2m: subtract m unless t (with its top limb t[n]) is below m.
  L u[N] = {};
  const L br = sub(u, t, m, n);
  const L keep = (t[n] ^ 1) & br;
  select(r, t, u, mask_of(keep), n);
}

// The working space of a product still holds its result when it has returned. After a secret
// one, a product of public values, called from the same function, covers that; the read
// through a volatile keeps the compiler from leaving it out.
template <class L, std::size_t N>
[[gnu::always_inline]] inline void cover_product(const modulus<L, N>& md) noexcept {
  L spare[N];
  mont_mul(spare, md.one.data(), md.one.data(), md);
  [[maybe_unused]] volatile L used = spare[0];
}

// r = a + b mod m (a, b < m).
template <class L, std::size_t N>
constexpr void mod_add(L* r, const L* a, const L* b, const modulus<L, N>& md) noexcept {
  L t[N] = {}, u[N] = {};
  const L c = add(t, a, b, md.n);
  const L br = sub(u, t, md.m.data(), md.n);
  select(r, t, u, mask_of<L>((c ^ 1) & br), md.n);
}
// r = a - b mod m (a, b < m).
template <class L, std::size_t N>
constexpr void mod_sub(L* r, const L* a, const L* b, const modulus<L, N>& md) noexcept {
  L t[N] = {}, u[N] = {};
  const L br = sub(t, a, b, md.n);
  add(u, t, md.m.data(), md.n);
  select(r, u, t, mask_of(br), md.n);
}

// r = a^e (Montgomery form in and out) for a public exponent e of e_bits bits.
// SecretBase leaves nothing of the result on the stack, for one more product.
template <bool SecretBase = false, class L, std::size_t N, std::size_t E>
constexpr void mont_pow(L* r, const L* a, const std::array<L, E>& e, std::size_t e_bits,
                        const modulus<L, N>& md) noexcept {
  L acc[N] = {};
  for (std::size_t i = 0; i < md.n; ++i)
    acc[i] = md.one[i];
  for (std::size_t i = e_bits; i-- > 0;) {
    mont_mul(acc, acc, acc, md);
    if (bit(e.data(), i))
      mont_mul(acc, acc, a, md);
  }
  for (std::size_t i = 0; i < md.n; ++i)
    r[i] = acc[i];
  if constexpr (SecretBase) {
    if !consteval {
      cover_product(md);
      wipe_object(acc);
    }
  }
}

// The modulus m[0..n) (odd, above 1) with its constants. Public data: variable time.
template <class L, std::size_t N>
constexpr modulus<L, N> make_modulus(const L* m, std::size_t n) noexcept {
  modulus<L, N> md{};
  for (std::size_t i = 0; i < n; ++i)
    md.m[i] = m[i];
  md.n = n;
  md.minv = neg_inverse(m[0]);
  // R mod m: start from 2^(bits-1) < m and double up to 2^(w n).
  const std::size_t bits = bit_length(m, n);
  L x[N] = {};
  x[(bits - 1) / limb_bits<L>] = L(1) << ((bits - 1) % limb_bits<L>);
  for (std::size_t i = bits - 1; i < n * limb_bits<L>; ++i)
    mod_add(x, x, x, md);
  for (std::size_t i = 0; i < n; ++i)
    md.one[i] = x[i];
  // R^2 mod m: 2 in Montgomery form is 2R; raised to the power w n it is 2^(w n) R = R^2.
  mod_add(x, x, x, md);
  const std::array<L, 1> e{L(n * limb_bits<L>)};
  mont_pow(md.r2.data(), x, e, limb_bits<L>, md);
  return md;
}
template <class L, std::size_t N>
constexpr modulus<L, N> make_modulus(const std::array<L, N>& m) noexcept {
  return make_modulus<L, N>(m.data(), N);
}

// Into Montgomery form: r = a R mod m, for any n-limb a (a < R; fully reduced).
template <class L, std::size_t N>
constexpr void to_mont(L* r, const L* a, const modulus<L, N>& md) noexcept {
  mont_mul(r, a, md.r2.data(), md);
}
template <class L, std::size_t N>
constexpr std::array<L, N> mont_of(const std::array<L, N>& a, const modulus<L, N>& md) noexcept {
  std::array<L, N> r{};
  to_mont(r.data(), a.data(), md);
  return r;
}
// Out of Montgomery form: r = a R^-1 mod m.
template <class L, std::size_t N>
constexpr void from_mont(L* r, const L* a, const modulus<L, N>& md) noexcept {
  L one[N] = {1};
  mont_mul(r, a, one, md);
}
// Any n-limb value reduced modulo m (into Montgomery form and back).
template <class L, std::size_t N>
constexpr void reduce(L* r, const L* a, const modulus<L, N>& md) noexcept {
  to_mont(r, a, md);
  from_mont(r, r, md);
}
// r = a^-1 (Montgomery form in and out) for a prime modulus: a^(m-2). Zero maps to zero.
template <class L, std::size_t N>
constexpr void mont_inv_prime(L* r, const L* a, const modulus<L, N>& md) noexcept {
  std::array<L, N> e = md.m;
  const L two[N] = {2};
  sub(e.data(), e.data(), two, md.n);
  mont_pow<true>(r, a, e, md.n * limb_bits<L>, md);
}

// Constant-time selection of table[index] (count entries of n limbs each) into r: every
// entry is read.
template <class L>
constexpr void table_select(L* r, const L* table, std::size_t count, std::size_t n,
                            L index) noexcept {
  for (std::size_t i = 0; i < n; ++i)
    r[i] = 0;
  for (std::size_t j = 0; j < count; ++j) {
    const L mask = eq_mask<L>(L(j), index);
    for (std::size_t i = 0; i < n; ++i)
      r[i] |= table[j * n + i] & mask;
  }
}

} // namespace vtr::crypto::detail::mp
