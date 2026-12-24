// Curve25519 arithmetic on the multiprecision core, templated on the limb type: the field
// GF(2^255 - 19) in Montgomery form, the X25519 Montgomery ladder (RFC 7748 section 5),
// the edwards25519 group in extended coordinates (RFC 8032 5.1.4), point encoding and
// decoding (5.1.2, 5.1.3), and the scalar field modulo L.
//
// Constant time: the ladder swaps with masks (mp::cswap) on every bit; Edwards scalar
// multiplication is a 4-bit fixed window over all 256 bits with a full table read per
// window; the addition law is complete. Decoding handles public input and may branch.
#pragma once

#include <array>
#include <cstddef>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/detail/mp.hpp>

namespace vtr::crypto::detail {

template <class L = mp::limb>
struct curve25519 {
  static constexpr std::size_t N = mp::limbs_for<L>(256);
  using fe = std::array<L, N>;
  using modulus = mp::modulus<L, N>;

  static constexpr modulus p = mp::make_modulus(
      mp::from_hex<L, N>("7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffed"));
  // The order of the prime-order subgroup, 2^252 + 27742317777372353535851937790883648493.
  static constexpr modulus l = mp::make_modulus(
      mp::from_hex<L, N>("1000000000000000000000000000000014def9dea2f79cd65812631a5cf5d3ed"));

  static constexpr fe a24 = mp::mont_of(fe{121665}, p);
  // d = -121665 / 121666 and 2d (RFC 8032 5.1), sqrt(-1) = 2^((p-1)/4).
  static constexpr fe d = mp::mont_of(
      mp::from_hex<L, N>("52036cee2b6ffe738cc740797779e89800700a4d4141d8ab75eb4dca135978a3"), p);
  static constexpr fe d2 = mp::mont_of(
      mp::from_hex<L, N>("2406d9dc56dffce7198e80f2eef3d13000e0149a8283b156ebd69b9426b2f159"), p);
  static constexpr fe sqrt_m1 = mp::mont_of(
      mp::from_hex<L, N>("2b8324804fc1df0b2b4d00993dfbd7a72f431806ad2fe478c4ee1b274a0ea0b0"), p);
  static constexpr fe base_x = mp::mont_of(
      mp::from_hex<L, N>("216936d3cd6e53fec0a4e231fdd6dc5c692cc7609525a7b2c9562d608f25d51a"), p);
  static constexpr fe base_y = mp::mont_of(
      mp::from_hex<L, N>("6666666666666666666666666666666666666666666666666666666666666658"), p);

  static fe mont(const fe& a) noexcept { return mp::mont_of(a, p); }
  // (p - 5) / 8, the exponent of the square root in decoding.
  static constexpr fe p58 =
      mp::from_hex<L, N>("0ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffd");

  static fe mul(const fe& a, const fe& c) noexcept {
    fe r;
    mp::mont_mul(r.data(), a.data(), c.data(), p);
    return r;
  }
  static fe add(const fe& a, const fe& c) noexcept {
    fe r;
    mp::mod_add(r.data(), a.data(), c.data(), p);
    return r;
  }
  static fe sub(const fe& a, const fe& c) noexcept {
    fe r;
    mp::mod_sub(r.data(), a.data(), c.data(), p);
    return r;
  }
  static fe invert(const fe& a) noexcept {
    fe r;
    mp::mont_inv_prime(r.data(), a.data(), p);
    return r;
  }
  static fe plain(const fe& a) noexcept {
    fe r;
    mp::from_mont(r.data(), a.data(), p);
    return r;
  }

  // One step of the ladder (RFC 7748 section 5): (x2, z2) is doubled and (x3, z3) becomes the
  // sum of the two. Never inlined: a step over public values then covers its working space.
  [[gnu::noinline]] static void ladder_step(fe& x2, fe& z2, fe& x3, fe& z3, const fe& x1) noexcept {
    const fe A = add(x2, z2), AA = mul(A, A);
    const fe B = sub(x2, z2), BB = mul(B, B);
    const fe E = sub(AA, BB);
    const fe C = add(x3, z3), D = sub(x3, z3);
    const fe DA = mul(D, A), CB = mul(C, B);
    fe s = add(DA, CB);
    x3 = mul(s, s);
    s = sub(DA, CB);
    z3 = mul(x1, mul(s, s));
    x2 = mul(AA, BB);
    z2 = mul(E, add(AA, mul(a24, E)));
  }

  // X25519(k, u) (RFC 7748 section 5): the scalar is clamped, the top bit of u masked and
  // u taken modulo p (non-canonical values are accepted, as the RFC requires).
  static void x25519(std::byte out[32], const std::byte k[32], const std::byte u[32]) noexcept {
    std::byte e[32];
    for (int i = 0; i < 32; ++i)
      e[i] = k[i];
    e[0] &= std::byte{248};
    e[31] &= std::byte{127};
    e[31] |= std::byte{64};
    fe scalar;
    mp::from_le(scalar.data(), N, e, 32);
    std::byte ub[32];
    for (int i = 0; i < 32; ++i)
      ub[i] = u[i];
    ub[31] &= std::byte{127};
    fe x1;
    mp::from_le(x1.data(), N, ub, 32);
    x1 = mont(x1); // reduces a non-canonical u
    fe x2 = p.one, z2{}, x3 = x1, z3 = p.one;
    L swap = 0;
    for (std::size_t t = 255; t-- > 0;) {
      const L kt = mp::bit(scalar.data(), t);
      swap ^= kt;
      mp::cswap(x2.data(), x3.data(), mp::mask_of(swap), N);
      mp::cswap(z2.data(), z3.data(), mp::mask_of(swap), N);
      swap = kt;
      ladder_step(x2, z2, x3, z3, x1);
    }
    mp::cswap(x2.data(), x3.data(), mp::mask_of(swap), N);
    mp::cswap(z2.data(), z3.data(), mp::mask_of(swap), N);
    fe zinv = invert(z2);
    fe r = mul(x2, zinv);
    mp::from_mont(r.data(), r.data(), p);
    mp::to_le(out, 32, r.data(), N);
    x2 = x3 = x1; // public values, for the step that covers the last one
    z2 = z3 = p.one;
    ladder_step(x2, z2, x3, z3, x1);
    [[maybe_unused]] volatile L covered = z2[0]; // so the compiler keeps the step
    mp::cover_product(p);
    for (fe* secret : {&scalar, &zinv, &r, &x2, &z2, &x3, &z3})
      wipe_object(*secret);
    wipe(e);
  }

  // ---- edwards25519 ----

  struct point {
    fe x, y, z, t; // extended coordinates, Montgomery form: x = X/Z, y = Y/Z, xy = T/Z
  };
  static constexpr point identity() noexcept { return {fe{}, p.one, p.one, fe{}}; }
  static point base() noexcept { return {base_x, base_y, p.one, mul(base_x, base_y)}; }

  // RFC 8032 5.1.4 (a = -1), complete. r may alias either input.
  static void add(point& r, const point& a, const point& c) noexcept {
    const fe A = mul(sub(a.y, a.x), sub(c.y, c.x));
    const fe B = mul(add(a.y, a.x), add(c.y, c.x));
    const fe C = mul(mul(a.t, d2), c.t);
    const fe D = mul(add(a.z, a.z), c.z);
    const fe E = sub(B, A), F = sub(D, C), G = add(D, C), H = add(B, A);
    r = {mul(E, F), mul(G, H), mul(F, G), mul(E, H)};
  }
  static void dbl(point& r, const point& a) noexcept {
    const fe A = mul(a.x, a.x), B = mul(a.y, a.y);
    fe C = mul(a.z, a.z);
    C = add(C, C);
    const fe H = add(A, B);
    const fe xy = add(a.x, a.y);
    const fe E = sub(H, mul(xy, xy));
    const fe G = sub(A, B), F = add(C, G);
    r = {mul(E, F), mul(G, H), mul(F, G), mul(E, H)};
  }
  // As weierstrass<C, L>::cover_working_space: after a secret multiplication.
  [[gnu::always_inline]] static void cover_working_space() noexcept {
    point spare = base();
    add(spare, spare, spare);
    [[maybe_unused]] volatile L added = spare.z[0];
    dbl(spare, spare);
    [[maybe_unused]] volatile L doubled = spare.z[0];
  }
  static void negate(point& r, const point& a) noexcept {
    r = a;
    r.x = sub(fe{}, a.x);
    r.t = sub(fe{}, a.t);
  }

  static void select(point& r, const point& a, const point& c, L mask) noexcept {
    mp::select(r.x.data(), a.x.data(), c.x.data(), mask, N);
    mp::select(r.y.data(), a.y.data(), c.y.data(), mask, N);
    mp::select(r.z.data(), a.z.data(), c.z.data(), mask, N);
    mp::select(r.t.data(), a.t.data(), c.t.data(), mask, N);
  }

  // r = k P for a 256-bit little-endian scalar k (plain limbs), in constant time.
  static void scalar_mul(point& r, const fe& k, const point& P) noexcept {
    point table[16];
    table[0] = identity();
    table[1] = P;
    for (std::size_t i = 2; i < 16; ++i) {
      if (i % 2 == 0)
        dbl(table[i], table[i / 2]);
      else
        add(table[i], table[i - 1], P);
    }
    point acc = identity(), chosen;
    for (std::size_t w = 64; w-- > 0;) {
      for (int i = 0; i < 4; ++i)
        dbl(acc, acc);
      const L nibble = (k[(4 * w) / mp::limb_bits<L>] >> ((4 * w) % mp::limb_bits<L>)) & 15;
      chosen = identity();
      for (std::size_t j = 0; j < 16; ++j)
        select(chosen, table[j], chosen, mp::eq_mask<L>(L(j), nibble));
      add(acc, acc, chosen);
    }
    r = acc;
    cover_working_space();
    wipe_object(acc);
    wipe_object(chosen);
  }

  // RFC 8032 5.1.2: y little-endian with the low bit of x in bit 255.
  static void encode(std::byte out[32], const point& P) noexcept {
    fe zinv = invert(P.z);
    const fe x = plain(mul(P.x, zinv)), y = plain(mul(P.y, zinv));
    mp::to_le(out, 32, y.data(), N);
    out[31] |= static_cast<std::byte>((x[0] & 1) << 7);
    wipe_object(zinv);
  }

  // RFC 8032 5.1.3, strictly: y >= p is refused, as is x = 0 with the sign bit set, and
  // a y with no x. Public input: branches.
  [[nodiscard]] static bool decode(point& P, const std::byte in[32]) noexcept {
    std::byte b[32];
    for (int i = 0; i < 32; ++i)
      b[i] = in[i];
    const unsigned sign = static_cast<unsigned>(b[31]) >> 7;
    b[31] &= std::byte{127};
    fe y;
    mp::from_le(y.data(), N, b, 32);
    if (!mp::less_mask(y.data(), p.m.data(), N))
      return false;
    y = mont(y);
    const fe yy = mul(y, y);
    const fe u = sub(yy, p.one);         // y^2 - 1
    const fe v = add(mul(d, yy), p.one); // d y^2 + 1
    const fe v3 = mul(mul(v, v), v);
    const fe v7 = mul(mul(v3, v3), v);
    fe x;
    mp::mont_pow(x.data(), mul(u, v7).data(), p58, 255, p);
    x = mul(mul(u, v3), x); // x = u v^3 (u v^7)^((p-5)/8)
    const fe vxx = mul(v, mul(x, x));
    if (mp::equal_mask(vxx.data(), u.data(), N) == 0) {
      const fe neg_u = sub(fe{}, u);
      if (mp::equal_mask(vxx.data(), neg_u.data(), N) == 0)
        return false;
      x = mul(x, sqrt_m1);
    }
    const fe xp = plain(x);
    const bool x_zero = mp::zero_mask(xp.data(), N) != 0;
    if (x_zero && sign == 1)
      return false;
    if ((xp[0] & 1) != sign)
      x = sub(fe{}, x);
    P = {x, y, p.one, mul(x, y)};
    return true;
  }

  // Whether P is one of the eight points whose order divides the cofactor: [8]P is the
  // identity exactly when [4]P is it or the point of order 2, (0, -1), the only two points
  // with x = 0. Public input.
  [[nodiscard]] static bool small_order(const point& P) noexcept {
    point r;
    dbl(r, P);
    dbl(r, r);
    return mp::zero_mask(r.x.data(), N) != 0;
  }

  // ---- the scalar field modulo L ----

  // A 64-byte little-endian value (a SHA-512 output) reduced modulo L: lo + hi 2^256, with
  // 2^256 = R, so in Montgomery form lo R + hi R^2.
  static void reduce_wide(fe& r, const std::byte in[64]) noexcept {
    fe lo, hi;
    mp::from_le(lo.data(), N, in, 32);
    mp::from_le(hi.data(), N, in + 32, 32);
    mp::to_mont(lo.data(), lo.data(), l);
    mp::to_mont(hi.data(), hi.data(), l);
    mp::to_mont(hi.data(), hi.data(), l);
    mp::mod_add(r.data(), lo.data(), hi.data(), l);
    mp::from_mont(r.data(), r.data(), l);
    mp::cover_product(l);
    wipe_object(lo); // in signing, the two give the nonce
    wipe_object(hi);
  }
  // (a + b c) mod L for a, b < L and any 256-bit c (b in Montgomery form times plain c is
  // the plain product).
  static void mul_add(fe& r, const fe& a, const fe& b, const fe& c) noexcept {
    fe bm;
    mp::to_mont(bm.data(), b.data(), l);
    fe prod;
    mp::mont_mul(prod.data(), bm.data(), c.data(), l);
    mp::mod_add(r.data(), a.data(), prod.data(), l);
    mp::cover_product(l);
    wipe_object(prod); // in signing, b is public and c the key
  }
};

} // namespace vtr::crypto::detail
