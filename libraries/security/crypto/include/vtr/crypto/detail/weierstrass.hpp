// P-256 and P-384 (FIPS 186-5, SP 800-186): short Weierstrass curves y^2 = x^3 - 3x + b
// over the multiprecision core's Montgomery fields, templated on the limb type.
//
// Points are projective (X : Y : Z) with the complete formulas of Renes, Costello and
// Batina, "Complete addition formulas for prime order elliptic curves" (2016), algorithms
// 4 (addition) and 6 (doubling) for a = -3: one formula for every pair of inputs,
// including the point at infinity (0 : 1 : 0) and doubling through addition, so scalar
// multiplication has no exceptional case to branch on. Scalar multiplication is a 4-bit
// fixed window over every bit of the scalar with a table read in full for each window
// (mp::table_select): no secret-dependent branch or index.
//
// Decoding a peer's point (SEC 1 2.3.4, uncompressed only) checks the prefix and length,
// that both coordinates are below p, and the curve equation. The point at infinity has no
// uncompressed encoding, so it is refused by the length check. The curves have cofactor 1:
// every point on the curve is in the prime-order group.
#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <vtr/crypto/detail/mp.hpp>

namespace vtr::crypto::detail {

struct p256_params {
  static constexpr std::size_t bits = 256;
  static constexpr bool generator_table = true; // key generation and signing: generator_comb.hpp
  static constexpr char p[] = "ffffffff00000001000000000000000000000000ffffffffffffffffffffffff";
  static constexpr char n[] = "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551";
  static constexpr char b[] = "5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b";
  static constexpr char gx[] = "6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296";
  static constexpr char gy[] = "4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5";
};

struct p384_params {
  static constexpr std::size_t bits = 384;
  static constexpr bool generator_table = false;
  static constexpr char p[] = "fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffeff"
                              "ffffff0000000000000000ffffffff";
  static constexpr char n[] = "ffffffffffffffffffffffffffffffffffffffffffffffffc7634d81f4372ddf58"
                              "1a0db248b0a77aecec196accc52973";
  static constexpr char b[] = "b3312fa7e23ee7e4988e056be3f82d19181d9c6efe8141120314088f5013875ac6"
                              "56398d8a2ed19d2a85c8edd3ec2aef";
  static constexpr char gx[] = "aa87ca22be8b05378eb1c71ef320ad746e1d3b628ba79b9859f741e082542a3855"
                               "02f25dbf55296c3a545e3872760ab7";
  static constexpr char gy[] = "3617de4a96262c6f5d9e98bf9292dc29f8f41dbd289a147ce9da3113b5f0b8c00a"
                               "60b1ce1d7e819d7a431d7c90ea0e5f";
};

template <class C, class L = mp::limb>
struct weierstrass {
  static constexpr std::size_t bytes = C::bits / 8;
  static constexpr std::size_t N = mp::limbs_for<L>(C::bits);
  static constexpr bool has_generator_table = C::generator_table;
  static_assert(N * mp::limb_bits<L> == C::bits, "the windows cover the scalar exactly");
  using fe = std::array<L, N>;
  using modulus = mp::modulus<L, N>;

  static constexpr modulus p = mp::make_modulus(mp::from_hex<L, N>(C::p));
  static constexpr modulus n = mp::make_modulus(mp::from_hex<L, N>(C::n));
  static constexpr fe b = mp::mont_of(mp::from_hex<L, N>(C::b), p);
  static constexpr fe gx = mp::mont_of(mp::from_hex<L, N>(C::gx), p);
  static constexpr fe gy = mp::mont_of(mp::from_hex<L, N>(C::gy), p);

  struct point {
    fe x, y, z; // Montgomery form; infinity has z == 0
  };

  static constexpr point infinity() noexcept { return {fe{}, p.one, fe{}}; }
  static constexpr point generator() noexcept { return {gx, gy, p.one}; }

  static constexpr fe mul(const fe& a, const fe& c) noexcept {
    fe r;
    mp::mont_mul(r.data(), a.data(), c.data(), p);
    return r;
  }
  static constexpr fe add(const fe& a, const fe& c) noexcept {
    fe r;
    mp::mod_add(r.data(), a.data(), c.data(), p);
    return r;
  }
  static constexpr fe sub(const fe& a, const fe& c) noexcept {
    fe r;
    mp::mod_sub(r.data(), a.data(), c.data(), p);
    return r;
  }
  static constexpr fe triple(const fe& a) noexcept { return add(add(a, a), a); }

  // RCB 2016 algorithm 4 (a = -3): r = a + c for any two points. r may alias either.
  static constexpr void add(point& r, const point& a, const point& c) noexcept {
    const fe xx = mul(a.x, c.x), yy = mul(a.y, c.y), zz = mul(a.z, c.z);
    const fe xy = sub(mul(add(a.x, a.y), add(c.x, c.y)), add(xx, yy));
    const fe yz = sub(mul(add(a.y, a.z), add(c.y, c.z)), add(yy, zz));
    const fe xz = sub(mul(add(a.x, a.z), add(c.x, c.z)), add(xx, zz));
    const fe bzz3 = triple(sub(xz, mul(b, zz)));
    const fe yy_m = sub(yy, bzz3), yy_p = add(yy, bzz3);
    const fe zz3 = triple(zz);
    const fe bxz3 = triple(sub(mul(b, xz), add(zz3, xx)));
    const fe xx3 = sub(triple(xx), zz3);
    r.x = sub(mul(yy_p, xy), mul(yz, bxz3));
    r.y = add(mul(yy_p, yy_m), mul(xx3, bxz3));
    r.z = add(mul(yy_m, yz), mul(xy, xx3));
  }

  // RCB 2016 algorithm 6 (a = -3): r = 2a. r may alias a.
  static constexpr void dbl(point& r, const point& a) noexcept {
    const fe xx = mul(a.x, a.x), yy = mul(a.y, a.y), zz = mul(a.z, a.z);
    fe xy2 = mul(a.x, a.y);
    xy2 = add(xy2, xy2);
    fe xz2 = mul(a.x, a.z);
    xz2 = add(xz2, xz2);
    const fe bzz3 = triple(sub(mul(b, zz), xz2));
    const fe yy_m = sub(yy, bzz3), yy_p = add(yy, bzz3);
    const fe y_frag = mul(yy_p, yy_m), x_frag = mul(yy_m, xy2);
    const fe zz3 = triple(zz);
    const fe bxz6 = triple(sub(mul(b, xz2), add(zz3, xx)));
    const fe xx3_m_zz3 = sub(triple(xx), zz3);
    fe yz2 = mul(a.y, a.z);
    yz2 = add(yz2, yz2);
    fe z = mul(yz2, yy);
    z = add(z, z);
    r.y = add(y_frag, mul(xx3_m_zz3, bxz6));
    r.x = sub(x_frag, mul(bxz6, yz2));
    r.z = add(z, z);
  }

  // After a secret multiplication: the working space of the last add and dbl still holds the
  // result's projective coordinates, whose z tells bits of the scalar (Naccache, Smart and
  // Stern, "Projective coordinates leak", 2004). An addition and a doubling of the generator,
  // called from the same function, cover it.
  [[gnu::always_inline]] static void cover_working_space() noexcept {
    point spare = generator();
    add(spare, spare, spare);
    [[maybe_unused]] volatile L added = spare.z[0];
    dbl(spare, spare);
    [[maybe_unused]] volatile L doubled = spare.z[0];
  }

  static void select(point& r, const point& a, const point& c, L mask) noexcept {
    mp::select(r.x.data(), a.x.data(), c.x.data(), mask, N);
    mp::select(r.y.data(), a.y.data(), c.y.data(), mask, N);
    mp::select(r.z.data(), a.z.data(), c.z.data(), mask, N);
  }

  // r = k P for a plain (not Montgomery) scalar k of N limbs, in constant time: every one
  // of the bits / 4 windows doubles four times, reads the whole table and adds.
  static void scalar_mul(point& r, const fe& k, const point& P) noexcept {
    point table[16];
    table[0] = infinity();
    table[1] = P;
    for (std::size_t i = 2; i < 16; ++i) {
      if (i % 2 == 0)
        dbl(table[i], table[i / 2]);
      else
        add(table[i], table[i - 1], P);
    }
    point acc = infinity(), chosen;
    for (std::size_t w = C::bits / 4; w-- > 0;) {
      for (int i = 0; i < 4; ++i)
        dbl(acc, acc);
      const L nibble = (k[(4 * w) / mp::limb_bits<L>] >> ((4 * w) % mp::limb_bits<L>)) & 15;
      chosen = infinity();
      for (std::size_t j = 0; j < 16; ++j)
        select(chosen, table[j], chosen, mp::eq_mask<L>(L(j), nibble));
      add(acc, acc, chosen);
    }
    r = acc;
    cover_working_space();
    wipe_object(acc);
    wipe_object(chosen); // it tells the scalar's last digit
  }

  // All ones when P is the point at infinity.
  static L infinity_mask(const point& P) noexcept { return mp::zero_mask(P.z.data(), N); }

  // The affine coordinates, out of Montgomery form (zeros for infinity).
  static void to_affine(fe& x, fe& y, const point& P) noexcept {
    fe zinv;
    mp::mont_inv_prime(zinv.data(), P.z.data(), p);
    x = mul(P.x, zinv);
    y = mul(P.y, zinv);
    mp::from_mont(x.data(), x.data(), p);
    mp::from_mont(y.data(), y.data(), p);
    mp::cover_product(p);
    wipe_object(zinv); // z depends on the scalar's digits, not on the point alone
  }

  // y^2 == x^3 - 3x + b, for x and y in Montgomery form.
  [[nodiscard]] static bool on_curve(const fe& x, const fe& y) noexcept {
    const fe lhs = mul(y, y);
    const fe rhs = add(sub(mul(mul(x, x), x), triple(x)), b);
    return mp::equal_mask(lhs.data(), rhs.data(), N) != 0;
  }

  // An uncompressed SEC 1 point (0x04 || X || Y), validated. Public input: may branch.
  [[nodiscard]] static bool decode(point& P, std::span<const std::byte> in) noexcept {
    if (in.size() != 1 + 2 * bytes || in[0] != std::byte{4})
      return false;
    fe x, y;
    mp::from_be(x.data(), N, in.data() + 1, bytes);
    mp::from_be(y.data(), N, in.data() + 1 + bytes, bytes);
    if (!mp::less_mask(x.data(), p.m.data(), N) || !mp::less_mask(y.data(), p.m.data(), N))
      return false;
    mp::to_mont(x.data(), x.data(), p);
    mp::to_mont(y.data(), y.data(), p);
    if (!on_curve(x, y))
      return false;
    P = {x, y, p.one};
    return true;
  }

  // 0x04 || X || Y of a point other than infinity.
  static void encode(std::byte* out, const point& P) noexcept {
    fe x, y;
    to_affine(x, y, P);
    out[0] = std::byte{4};
    mp::to_be(out + 1, bytes, x.data(), N);
    mp::to_be(out + 1 + bytes, bytes, y.data(), N);
  }
};

} // namespace vtr::crypto::detail
