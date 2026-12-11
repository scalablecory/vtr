// The multiprecision core (detail/mp.hpp) with both limb widths: Montgomery
// multiplication, addition, subtraction, exponentiation and inversion against Python's
// integers (tools/crypto-vectors/mp_vectors.py: the curve fields and orders, Ed25519's L,
// RSA-sized moduli including one whose length is not a multiple of the limb, with 0, 1,
// m - 1 and other edges), and the constant-time helpers.
#include "vectors.hpp"
#include <algorithm>
#include <cstdint>
#include <vtr/crypto/detail/mp.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::crypto::detail;
using namespace vtr::crypto::testing;

namespace {

template <class L>
constexpr std::size_t max_limbs = mp::limbs_for<L>(4096);

template <class L>
struct big {
  std::array<L, max_limbs<L>> v{};
};

template <class L>
big<L> parse(const std::string& h, std::size_t n) {
  const auto b = hex(h);
  big<L> r;
  mp::from_be(r.v.data(), n, b.data(), b.size());
  return r;
}

template <class L>
std::string show(const big<L>& a, std::size_t bytes, std::size_t n) {
  std::vector<std::byte> b(bytes);
  mp::to_be(b.data(), bytes, a.v.data(), n);
  return to_hex(b);
}

template <class L>
int run_vectors() {
  int cases = 0;
  for (const auto& c : read_vectors("mp_vectors.rsp")) {
    const auto mb = hex(c["M"]);
    std::size_t bits = 0;
    {
      std::array<L, max_limbs<L>> tmp{};
      mp::from_be(tmp.data(), max_limbs<L>, mb.data(), mb.size());
      bits = mp::bit_length(tmp.data(), max_limbs<L>);
    }
    const std::size_t n = mp::limbs_for<L>(bits);
    const auto m = parse<L>(c["M"], n);
    const auto md = mp::make_modulus<L, max_limbs<L>>(m.v.data(), n);
    const auto a = parse<L>(c["A"], n), b = parse<L>(c["B"], n);
    const std::size_t bytes = mb.size();
    big<L> am, bm, r;
    mp::to_mont(am.v.data(), a.v.data(), md);
    mp::to_mont(bm.v.data(), b.v.data(), md);
    mp::mont_mul(r.v.data(), am.v.data(), bm.v.data(), md);
    mp::from_mont(r.v.data(), r.v.data(), md);
    CHECK_EQ(show(r, bytes, n), c["MUL"]);
    mp::mod_add(r.v.data(), a.v.data(), b.v.data(), md);
    CHECK_EQ(show(r, bytes, n), c["ADD"]);
    mp::mod_sub(r.v.data(), a.v.data(), b.v.data(), md);
    CHECK_EQ(show(r, bytes, n), c["SUB"]);
    const auto eb = hex(c["E"]);
    std::array<L, 8 / sizeof(L)> e{};
    mp::from_be(e.data(), e.size(), eb.data(), eb.size());
    mp::mont_pow(r.v.data(), am.v.data(), e, 64, md);
    mp::from_mont(r.v.data(), r.v.data(), md);
    CHECK_EQ(show(r, bytes, n), c["POW"]);
    if (c["prime"] == "1") {
      mp::mont_inv_prime(r.v.data(), am.v.data(), md);
      mp::from_mont(r.v.data(), r.v.data(), md);
      CHECK_EQ(show(r, bytes, n), c["INV"]);
    }
    ++cases;
  }
  return cases;
}

} // namespace

TEST_CASE("crypto mp: 64-bit limbs against Python integers") {
#if defined(__SIZEOF_INT128__)
  CHECK_EQ(run_vectors<std::uint64_t>(), 426);
#else
  SKIP("no unsigned __int128 on this target");
#endif
}

TEST_CASE("crypto mp: 32-bit limbs against Python integers") {
  CHECK_EQ(run_vectors<std::uint32_t>(), 426);
}

template <class L>
static void helpers() {
  // -m^-1 mod 2^w for every odd low limb class.
  for (L m0 = 1; m0 < 2000; m0 += 2)
    CHECK_EQ(L(m0 * L(0 - mp::neg_inverse(m0))), L(1));
  const L big_odd = L(~L(0) - 4);
  CHECK_EQ(L(big_odd * L(0 - mp::neg_inverse(big_odd))), L(1));
  L a[3] = {5, 0, 7}, b[3] = {5, 0, 8}, z[3] = {};
  CHECK(mp::less_mask(a, b, 3) == L(~L(0)));
  CHECK(mp::less_mask(b, a, 3) == 0);
  CHECK(mp::less_mask(a, a, 3) == 0);
  CHECK(mp::zero_mask(z, 3) == L(~L(0)));
  CHECK(mp::zero_mask(a, 3) == 0);
  const L even[3] = {0, 2, 0}, top[3] = {0, 0, L(L(1) << (mp::limb_bits<L> - 1))};
  CHECK(mp::zero_mask(even, 3) == 0);
  CHECK(mp::zero_mask(top, 3) == 0);
  CHECK(mp::equal_mask(a, a, 3) == L(~L(0)));
  CHECK(mp::equal_mask(a, b, 3) == 0);
  CHECK(mp::eq_mask<L>(L(9), L(9)) == L(~L(0)));
  CHECK(mp::eq_mask<L>(L(9), L(8)) == 0);
  CHECK(mp::nonzero_bit<L>(L(1) << (mp::limb_bits<L> - 1)) == 1);
  mp::cswap(a, b, L(0), 3);
  CHECK(a[2] == 7);
  mp::cswap(a, b, L(~L(0)), 3);
  CHECK(a[2] == 8 && b[2] == 7);
  L r[3];
  mp::select(r, a, b, L(~L(0)), 3);
  CHECK(r[2] == 8);
  mp::select(r, a, b, L(0), 3);
  CHECK(r[2] == 7);
  // Carries and borrows across every limb.
  const L ones[3] = {L(~L(0)), L(~L(0)), L(~L(0))}, one[3] = {1, 0, 0};
  CHECK(mp::add(r, ones, one, 3) == 1);
  CHECK(mp::zero_mask(r, 3) == L(~L(0)));
  CHECK(mp::sub(r, z, one, 3) == 1);
  CHECK(mp::equal_mask(r, ones, 3) == L(~L(0)));
  // A table read selects exactly one entry.
  const L table[4 * 2] = {1, 2, 3, 4, 5, 6, 7, 8};
  mp::table_select(r, table, 4, 2, L(2));
  CHECK(r[0] == 5 && r[1] == 6);
  // Byte order both ways, with lengths that are not a multiple of the limb.
  const std::byte be[5] = {std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}, std::byte{5}};
  L v[2];
  mp::from_be(v, 2, be, 5);
  CHECK(v[0] == (sizeof(L) == 8 ? L(0x0102030405) : L(0x02030405)));
  std::byte out[5];
  mp::to_be(out, 5, v, 2);
  CHECK(std::equal(out, out + 5, be));
  mp::from_le(v, 2, be, 5);
  mp::to_le(out, 5, v, 2);
  CHECK(std::equal(out, out + 5, be));
}

TEST_CASE("crypto mp: masks, carries, selection and byte order, both widths") {
  helpers<std::uint32_t>();
#if defined(__SIZEOF_INT128__)
  helpers<std::uint64_t>();
#endif
}

TEST_CASE("crypto mp: reduce takes any value below R, including above the modulus") {
  using L = std::uint32_t;
  // m = 2^64 - 59 (prime) in two limbs: R = 2^64, so R - 1 = m + 58.
  const std::array<L, 2> m = {L(0xffffffc5), L(0xffffffff)};
  const auto md = mp::make_modulus(m);
  const L x[2] = {L(0xffffffff), L(0xffffffff)};
  L r[2];
  mp::reduce(r, x, md);
  CHECK(r[0] == 58 && r[1] == 0);
  const L y[2] = {L(0xffffffc5), L(0xffffffff)}; // m itself reduces to 0
  mp::reduce(r, y, md);
  CHECK(r[0] == 0 && r[1] == 0);
}
