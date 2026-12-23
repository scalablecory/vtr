// The multiplication of P-256's generator by a comb (detail/generator_comb.hpp), at both limb
// widths: every table entry and many scalars against the general multiplication, which the
// Wycheproof and RFC 6979 sets of ecdsa_test.cpp check. And what a signature leaves on the
// stack.
#include "vectors.hpp"
#include <cstring>
#include <random>
#include <vtr/crypto/detail/ec.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/own_stack.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::crypto::detail;
using namespace vtr::crypto::testing;

namespace {

using wide_limbs = weierstrass<p256_params>;
using narrow_limbs = weierstrass<p256_params, std::uint32_t>;

// The point's encoding, or "infinity".
template <class W>
std::string shown(const typename W::point& P) {
  if (W::infinity_mask(P) != 0)
    return "infinity";
  std::byte out[1 + 2 * W::bytes];
  W::encode(out, P);
  return to_hex(out);
}

// 2^bit as a plain scalar.
template <class W>
typename W::fe power_of_two(std::size_t bit) {
  using limb = typename W::fe::value_type;
  typename W::fe r{};
  r[bit / mp::limb_bits<limb>] = limb{1} << (bit % mp::limb_bits<limb>);
  return r;
}

template <class W>
void table_entries() {
  using comb = generator_comb<W>;
  static_assert(sizeof comb::table == 1024);
  for (std::size_t c = 0; c < comb::combs; ++c)
    for (std::size_t j = 0; j < comb::entries; ++j) {
      // The scalar this entry stands for, modulo n.
      auto k = power_of_two<W>(comb::bit_of(c, comb::teeth - 1, 0));
      for (std::size_t t = 0; t + 1 < comb::teeth; ++t) {
        const auto part = power_of_two<W>(comb::bit_of(c, t, 0));
        if ((j >> t & 1) != 0)
          mp::mod_add(k.data(), k.data(), part.data(), W::n);
        else
          mp::mod_sub(k.data(), k.data(), part.data(), W::n);
      }
      typename W::point expected, held;
      W::scalar_mul(expected, k, W::generator());
      const auto* at = comb::table[c].data() + 2 * W::N * j;
      std::memcpy(held.x.data(), at, sizeof held.x);
      std::memcpy(held.y.data(), at + W::N, sizeof held.y);
      held.z = W::p.one;
      CHECK_EQ(shown<W>(held), shown<W>(expected));
    }
}

template <class W>
bool agrees(const typename W::fe& k) {
  typename W::point by_comb, general;
  generator_mul<W>(by_comb, k);
  W::scalar_mul(general, k, W::generator());
  return shown<W>(by_comb) == shown<W>(general);
}

// n + delta (delta may be negative), as a plain scalar below 2^256.
template <class W>
typename W::fe near_order(int delta) {
  auto k = W::n.m;
  const typename W::fe by{static_cast<typename W::fe::value_type>(delta < 0 ? -delta : delta)};
  if (delta < 0)
    mp::sub(k.data(), k.data(), by.data(), W::N);
  else
    mp::add(k.data(), k.data(), by.data(), W::N);
  return k;
}

template <class W>
void edge_scalars() {
  using limb = typename W::fe::value_type;
  typename W::point P;
  generator_mul<W>(P, typename W::fe{});
  CHECK_EQ(shown<W>(P), std::string("infinity"));
  generator_mul<W>(P, W::n.m);
  CHECK_EQ(shown<W>(P), std::string("infinity"));
  generator_mul<W>(P, typename W::fe{1});
  CHECK_EQ(shown<W>(P), shown<W>(W::generator()));
  for (unsigned small = 0; small <= 17; ++small)
    CHECK(agrees<W>(typename W::fe{limb(small)}));
  for (int delta = -9; delta <= 9; ++delta)
    CHECK(agrees<W>(near_order<W>(delta)));
  typename W::fe ones;
  ones.fill(static_cast<limb>(~limb{0}));
  CHECK(agrees<W>(ones));
}

// Single bits, and runs of ones that start and end at each edge of the comb's words.
template <class W>
void patterned_scalars() {
  for (std::size_t bit = 0; bit < 256; ++bit)
    CHECK(agrees<W>(power_of_two<W>(bit)));
  for (std::size_t from = 0; from < 256; from += 31)
    for (std::size_t length : {2u, 31u, 32u, 33u, 64u, 65u, 127u, 200u}) {
      typename W::fe k{};
      for (std::size_t bit = from; bit < from + length && bit < 256; ++bit) {
        const auto one = power_of_two<W>(bit);
        mp::add(k.data(), k.data(), one.data(), W::N);
      }
      CHECK(agrees<W>(k));
    }
}

template <class W>
void random_scalars() {
  std::mt19937_64 random(12);
  for (int i = 0; i < 200; ++i) {
    typename W::fe k;
    for (auto& part : k)
      part = static_cast<typename W::fe::value_type>(random());
    CHECK(agrees<W>(k));
  }
}

} // namespace

TEST_CASE("crypto ec: each entry of P-256's generator table is the multiple it stands for") {
  table_entries<wide_limbs>();
  table_entries<narrow_limbs>();
}

TEST_CASE("crypto ec: the comb multiplies the generator by 0, 1, the order and its neighbours") {
  edge_scalars<wide_limbs>();
  edge_scalars<narrow_limbs>();
}

TEST_CASE("crypto ec: the comb agrees with the general multiplication on bits and runs of ones") {
  patterned_scalars<wide_limbs>();
  patterned_scalars<narrow_limbs>();
}

TEST_CASE("crypto ec: the comb agrees with the general multiplication on random scalars") {
  random_scalars<wide_limbs>();
  random_scalars<narrow_limbs>();
}

TEST_CASE("crypto ec: P-384 has no generator table and multiplies as before") {
  CHECK(!weierstrass<p384_params>::has_generator_table);
  CHECK(agrees<weierstrass<p384_params>>(weierstrass<p384_params>::fe{12345}));
}

#if defined(VTR_TESTING_OWN_STACK)
// Evidence for GCC 14 at -Og (linux-gcc) and Clang 20 at -O2 (linux-clang) with this one key
// and message, not a guarantee (own_stack.hpp).
TEST_CASE("crypto ecdsa: a P-256 signature leaves no key and no nonce on the stack") {
  using W = wide_limbs;
  // RFC 6979 A.2.5, message "sample", SHA-256: the key and the nonce it gives.
  const auto key = hex("c9afa9d845ba75166b5c215767b1d6934e50c3db36e89b127b8a622b120f6721");
  const auto nonce = hex("a6e3c57dd01abe90086538398355dd4c3b17aa873382b0f24d6129493d8aad60");
  const auto r = hex("efd48b2aacb6a8fd1140dd9cd45e81d69d2c877b56aaf991c34d0ea84eaf3716");
  const char message[] = "sample";
  const auto digest = crypto::sha256::hash(std::as_bytes(std::span(message, 6)));
  std::byte out[64];
  bool ok = false;
  auto sign = [&] {
    ok = ecdsa_sign_digest<W, crypto::sha256>(out, key.data(), digest, {}).has_value();
  };
  vtr::testing::own_stack stack;
  stack.run(sign);
  REQUIRE(ok);
  REQUIRE(std::memcmp(out, r.data(), 32) == 0); // so it used this nonce

  std::string left;
  auto look = [&](const char* what, const auto& secret) {
    if (stack.holds(std::as_bytes(std::span(secret))))
      left += std::string(" ") + what;
  };
  look("d's octets", key);
  look("k's octets", nonce);
  W::fe d_limbs, k_limbs, form;
  mp::from_be(d_limbs.data(), W::N, key.data(), key.size());
  mp::from_be(k_limbs.data(), W::N, nonce.data(), nonce.size());
  // The K and V that gave the nonce, which is the last V.
  std::array<std::byte, 32> K{}, V;
  V.fill(std::byte{1});
  for (std::byte step : {std::byte{0}, std::byte{1}}) {
    crypto::hmac<crypto::sha256> m(K);
    m.update(V);
    m.update(std::span(&step, 1));
    m.update(key);
    m.update(digest); // below n, so bits2octets leaves it as it is
    K = m.finish();
    V = crypto::hmac<crypto::sha256>::mac(K, V);
  }
  REQUIRE(to_hex(crypto::hmac<crypto::sha256>::mac(K, V)) == to_hex(nonce));
  look("K", K);
  look("V", V);
  look("d", d_limbs);
  look("k", k_limbs);
  look("k recoded", generator_comb<W>::recode(k_limbs));
  mp::to_mont(form.data(), d_limbs.data(), W::n);
  look("d in Montgomery form", form);
  mp::to_mont(form.data(), k_limbs.data(), W::n);
  look("k in Montgomery form", form);
  mp::mont_inv_prime(form.data(), form.data(), W::n);
  look("k^-1 in Montgomery form", form);
  CHECK_EQ(left, "");
}

// The schedule starts with the block's words, in this machine's byte order.
template <class H, class Word>
void hashing_leaves_no_block() {
  std::array<std::byte, 3 * H::block_size> message;
  for (std::size_t i = 0; i < message.size(); ++i)
    message[i] = static_cast<std::byte>(i * 7 + i / 64);
  H hasher; // not finished: the padding's block would cover the last one's schedule
  auto hash = [&] { hasher.update(message); };
  vtr::testing::own_stack stack;
  stack.run(hash);
  for (std::size_t block = 0; block < 3; ++block) {
    std::array<Word, 4> words; // the first of its schedule
    for (std::size_t i = 0; i < words.size(); ++i) {
      const std::byte* at = message.data() + block * H::block_size + i * sizeof(Word);
      words[i] = 0;
      for (std::size_t j = 0; j < sizeof(Word); ++j)
        words[i] = static_cast<Word>(words[i] << 8 | std::to_integer<Word>(at[j]));
    }
    CHECK(!stack.holds_object(words));
  }
}

TEST_CASE("crypto sha2: hashing leaves no block's message schedule on the stack") {
  hashing_leaves_no_block<crypto::sha256, std::uint32_t>();
  hashing_leaves_no_block<crypto::sha512, std::uint64_t>();
}

TEST_CASE("crypto drbg: a generated secret is not left on the stack") {
  random::seeded_source entropy(7);
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  REQUIRE(drbg.has_value());
  std::array<std::byte, 32> secret{};
  bool ok = false;
  auto generate = [&] { ok = drbg->generate(secret); };
  vtr::testing::own_stack stack;
  stack.run(generate);
  REQUIRE(ok);
  CHECK(!stack.holds(secret));
}

// The last addition's locals may still hold the result's z: nothing covers those.
TEST_CASE("crypto ec: a multiplication leaves no result, and its conversion no 1/z, on the stack") {
  using W = wide_limbs;
  W::point r, P = W::generator();
  W::fe k{0x123456789abcdef1, 0xfedcba9876543210, 0x0f1e2d3c4b5a6978, 0x1122334455667788};
  auto multiply = [&] { W::scalar_mul(r, k, P); };
  vtr::testing::own_stack multiplying, converting;
  multiplying.run(multiply);
  CHECK(!multiplying.holds_object(r.x));

  // The comb: neither the recoded scalar nor the entry its last digit chose.
  W::point by_comb;
  auto comb = [&] { generator_mul<W>(by_comb, k); };
  vtr::testing::own_stack combing;
  combing.run(comb);
  CHECK(!combing.holds_object(by_comb.x));
  CHECK(!combing.holds_object(generator_comb<W>::recode(k)));
  for (const auto& table : generator_comb<W>::table)
    for (std::size_t j = 0; j < generator_comb<W>::entries; ++j)
      CHECK(!combing.holds(std::as_bytes(std::span(table).subspan(2 * W::N * j, W::N))));

  W::fe x, y, inverse;
  auto convert = [&] { W::to_affine(x, y, r); };
  converting.run(convert);
  mp::mont_inv_prime(inverse.data(), r.z.data(), W::p);
  CHECK(!converting.holds_object(inverse));
}
#endif
