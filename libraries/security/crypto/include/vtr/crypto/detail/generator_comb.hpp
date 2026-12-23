// Multiplication of a curve's generator by a secret scalar with a table made by the compiler:
// key generation and signing. Verification multiplies public data and stays with
// weierstrass<C, L>::scalar_mul.
//
// A comb (Lim and Lee, "More flexible exponentiation with precomputation", 1994) of 4 teeth,
// 64 bits apart, and two such combs 32 bits apart: 31 doublings and 64 additions for 256
// bits. The digits are signed, so 8 table entries of a comb serve 16 digits (Hamburg, "Fast
// and compact elliptic-curve cryptography", 2012, signed all-bits-set form): 1,024 bytes.
//
// Recoding. For a scalar k, take d = (k + 2^256 - 1) / 2 mod n, and read each bit of d as +1
// or -1. Then the sum of (2 d_i - 1) 2^i is 2d - (2^256 - 1), which is k modulo n: right for
// every k below 2^256, even, zero or above n, as the generator has order n. It is one
// product and one addition modulo n, without a branch.
//
// A digit is +-2^s +-2^(s+64) +-2^(s+128) +-2^(s+192) with s of 0 or 32: never zero, and
// smaller than n, so no table entry is the point at infinity and no lookup needs one. The
// additions are the complete formulas of weierstrass.hpp, so the running sum may be infinity,
// the entry added or its negative.
//
// Constant time: each lookup reads its comb's whole table under masks, and the sign is a
// masked choice of y or -y. The digits, the last entry and the recoded scalar are wiped.
#pragma once

#include <array>
#include <cstddef>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/detail/weierstrass.hpp>

namespace vtr::crypto::detail {

template <class W>
struct generator_comb {
  using fe = typename W::fe;
  using point = typename W::point;
  using limb = typename fe::value_type;
  static constexpr std::size_t limbs = W::N; // of a coordinate

  static constexpr std::size_t teeth = 4, combs = 2;
  static constexpr std::size_t columns = W::bytes * 8 / (teeth * combs); // bits of a tooth
  static constexpr std::size_t entries = std::size_t{1} << (teeth - 1);
  static_assert(columns * teeth * combs == W::bytes * 8, "the teeth cover the scalar exactly");

  // The scalar's bit that `tooth` of `comb` reads in `column`.
  static constexpr std::size_t bit_of(std::size_t comb, std::size_t tooth,
                                      std::size_t column) noexcept {
    return column + columns * (comb + combs * tooth);
  }

  // Affine coordinates in Montgomery form, x then y; a comb's entries one after the other, as
  // mp::table_select reads them.
  using entry = std::array<limb, 2 * limbs>;
  using comb_table = std::array<limb, 2 * limbs * entries>;

  // power<I> from the one before it.
  template <std::size_t I>
  static constexpr point next_power() noexcept {
    if constexpr (I == 0) {
      return W::generator();
    } else {
      point r = power<I - 1>;
      for (std::size_t i = 0; i < columns; ++i)
        W::dbl(r, r);
      return r;
    }
  }
  // 2^(columns * I) G. One constant for each 32 doublings: a compiler limits the steps of
  // one constant's evaluation.
  template <std::size_t I>
  static constexpr point power = next_power<I>();

  // Entry j of a comb: its top tooth's power, plus the power of each lower tooth t where bit t
  // of j is set and minus it where not.
  template <std::size_t Comb>
  static constexpr std::array<point, entries> make_points() noexcept {
    const point base[teeth] = {power<Comb>, power<Comb + combs>, power<Comb + 2 * combs>,
                               power<Comb + 3 * combs>};
    std::array<point, entries> sum{};
    for (std::size_t j = 0; j < entries; ++j) {
      sum[j] = base[teeth - 1];
      for (std::size_t t = 0; t + 1 < teeth; ++t) {
        point term = base[t];
        if ((j >> t & 1) == 0)
          term.y = W::sub(fe{}, term.y);
        W::add(sum[j], sum[j], term);
      }
    }
    return sum;
  }
  template <std::size_t Comb>
  static constexpr std::array<point, entries> points = make_points<Comb>();

  // The inverse of the product of a comb's z: one inversion serves all its entries.
  template <std::size_t Comb>
  static constexpr fe z_inverse = [] {
    fe product = W::p.one;
    for (const point& P : points<Comb>)
      product = W::mul(product, P.z);
    mp::mont_inv_prime(product.data(), product.data(), W::p);
    return product;
  }();

  // The entries in affine form.
  template <std::size_t Comb>
  static constexpr comb_table make_table() noexcept {
    const std::array<point, entries>& sum = points<Comb>;
    fe before[entries]{}, product = W::p.one; // before[j]: the product of the z before j
    for (std::size_t j = 0; j < entries; ++j) {
      before[j] = product;
      product = W::mul(product, sum[j].z);
    }
    fe inverse = z_inverse<Comb>;
    comb_table out{};
    for (std::size_t j = entries; j-- > 0;) {
      const fe z = W::mul(inverse, before[j]);
      inverse = W::mul(inverse, sum[j].z);
      const fe x = W::mul(sum[j].x, z), y = W::mul(sum[j].y, z);
      for (std::size_t i = 0; i < limbs; ++i) {
        out[2 * limbs * j + i] = x[i];
        out[2 * limbs * j + limbs + i] = y[i];
      }
    }
    return out;
  }

  static constexpr comb_table table[combs] = {make_table<0>(), make_table<1>()};

  // 1/2 mod n in Montgomery form, and (2^256 - 1) / 2 mod n.
  static constexpr fe half = [] {
    fe h{}; // (n + 1) / 2, n being odd
    for (std::size_t i = 0; i < limbs; ++i)
      h[i] = W::n.m[i] >> 1 | (i + 1 < limbs ? W::n.m[i + 1] << (mp::limb_bits<limb> - 1) : 0);
    const fe one{1};
    mp::add(h.data(), h.data(), one.data(), limbs);
    return mp::mont_of(h, W::n);
  }();
  static constexpr fe offset = [] {
    fe ones{};
    for (auto& part : ones)
      part = static_cast<limb>(~limb{0});
    mp::mont_mul(ones.data(), ones.data(), half.data(), W::n);
    return ones;
  }();

  // d for the scalar k (the header comment's recoding).
  static constexpr fe recode(const fe& k) noexcept {
    fe d{};
    mp::mont_mul(d.data(), k.data(), half.data(), W::n);
    mp::mod_add(d.data(), d.data(), offset.data(), W::n);
    return d;
  }

  // r = k G for a plain (not Montgomery) scalar k, in constant time.
  static void mul(point& r, const fe& k) noexcept {
    fe d = recode(k);
    entry chosen;
    constexpr fe zero{};
    fe minus_y;
    point term;
    r = W::infinity();
    for (std::size_t column = columns; column-- > 0;) {
      if (column + 1 != columns)
        W::dbl(r, r);
      for (std::size_t comb = 0; comb < combs; ++comb) {
        limb digit = 0;
        for (std::size_t tooth = 0; tooth < teeth; ++tooth)
          digit |= mp::bit(d.data(), bit_of(comb, tooth, column)) << tooth;
        // A top bit of 0 is the negative of the entry with the other bits turned over.
        const limb negative = mp::mask_of<limb>(limb{1} ^ (digit >> (teeth - 1)));
        const limb index = (digit ^ negative) & (entries - 1);
        mp::table_select(chosen.data(), table[comb].data(), entries, 2 * limbs, index);
        for (std::size_t i = 0; i < limbs; ++i) {
          term.x[i] = chosen[i];
          term.y[i] = chosen[limbs + i];
        }
        // In place: W::sub's result would be a temporary that an unoptimized build keeps.
        mp::mod_sub(minus_y.data(), zero.data(), term.y.data(), W::p);
        mp::select(term.y.data(), minus_y.data(), term.y.data(), negative, limbs);
        term.z = W::p.one;
        W::add(r, r, term);
      }
    }
    W::cover_working_space();
    wipe_object(d);
    wipe_object(chosen); // these three tell the last digit
    wipe_object(minus_y);
    wipe_object(term);
  }
};

// r = k G for a secret scalar k: by the comb where the curve's parameters ask for its table.
template <class W>
void generator_mul(typename W::point& r, const typename W::fe& k) noexcept {
  if constexpr (W::has_generator_table)
    generator_comb<W>::mul(r, k);
  else
    W::scalar_mul(r, k, W::generator());
}

} // namespace vtr::crypto::detail
