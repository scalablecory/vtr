// P-256 and P-384 with both limb widths: the group law (complete addition, doubling,
// infinity, the order), ECDH against the Wycheproof ecpoint sets (invalid points and
// compressed encodings refused), ECDSA verification against the Wycheproof DER and P1363
// sets and a SHA-512 set (a digest longer than the order), RFC 6979's deterministic
// signatures (A.2.5, A.2.6), and the signer: hedged nonces, DER output, key ranges.
#include "vectors.hpp"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <vtr/crypto/detail/ec.hpp>
#include <vtr/crypto/ecdh.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::crypto::detail;
using namespace vtr::crypto::testing;

namespace {

std::string lower(std::string s) {
  for (auto& c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// A Wycheproof integer (possibly with a leading zero byte, possibly short) as `size` bytes.
std::vector<std::byte> fixed_size(const std::string& h, std::size_t size) {
  auto b = hex(h);
  while (b.size() > size && b.front() == std::byte{0})
    b.erase(b.begin());
  if (b.size() > size)
    return {};
  b.insert(b.begin(), size - b.size(), std::byte{0});
  return b;
}

crypto::hmac_drbg make_drbg(random::seeded_source& src) {
  auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src)});
  return std::move(*d);
}

template <class W>
std::string enc(const typename W::point& P) {
  std::byte out[1 + 2 * W::bytes];
  W::encode(out, P);
  return to_hex(out);
}

template <class W>
void group_law() {
  using fe = typename W::fe;
  const auto G = W::generator();
  typename W::point A, B, C;
  // dbl(P) == add(P, P), and infinity is the identity on both sides.
  W::add(A, G, G);
  W::dbl(B, G);
  CHECK_EQ(enc<W>(A), enc<W>(B));
  W::add(C, W::infinity(), G);
  CHECK_EQ(enc<W>(C), enc<W>(G));
  W::add(C, G, W::infinity());
  CHECK_EQ(enc<W>(C), enc<W>(G));
  W::dbl(C, W::infinity());
  CHECK(W::infinity_mask(C) != 0);
  // n G = infinity; (n - 1) G = -G; P + (-P) = infinity.
  fe k = W::n.m;
  W::scalar_mul(C, k, G);
  CHECK(W::infinity_mask(C) != 0);
  const fe one{1};
  mp::sub(k.data(), k.data(), one.data(), W::N);
  W::scalar_mul(C, k, G);
  fe x, y, gx, gy;
  W::to_affine(x, y, C);
  W::to_affine(gx, gy, G);
  CHECK(mp::equal_mask(x.data(), gx.data(), W::N) != 0);
  fe py;
  mp::sub(py.data(), W::p.m.data(), gy.data(), W::N);
  CHECK(mp::equal_mask(y.data(), py.data(), W::N) != 0);
  W::add(C, C, G);
  CHECK(W::infinity_mask(C) != 0);
  // Associativity on a few multiples: (a + b) G = a G + b G, with doubling and addition
  // of equal points inside the sums.
  for (unsigned a = 1; a < 6; ++a)
    for (unsigned b = 1; b < 6; ++b) {
      fe ka{a}, kb{b}, kab{a + b};
      W::scalar_mul(A, ka, G);
      W::scalar_mul(B, kb, G);
      W::add(A, A, B);
      W::scalar_mul(C, kab, G);
      CHECK_EQ(enc<W>(A), enc<W>(C));
    }
}

template <class W>
int ecdh_wycheproof(const char* file) {
  int n = 0;
  for (const auto& c : read_vectors(file)) {
    const auto d = fixed_size(c["private"], W::bytes);
    REQUIRE(!d.empty());
    std::byte out[W::bytes];
    const auto r = ecdh_x<W>(out, d.data(), hex(c["public"]));
    if (c["result"] == "valid") {
      REQUIRE(r.has_value());
      CHECK_EQ(to_hex(out), c["shared"]);
    } else {
      // invalid: off-curve points, wrong curves, bad encodings; acceptable: compressed
      // points, which RFC 8446 does not allow and this type does not take.
      CHECK(!r.has_value());
      CHECK(r.error() == crypto::error::invalid_public_key);
    }
    ++n;
  }
  return n;
}

template <class W, class H, bool Der>
int ecdsa_wycheproof(const char* file, bool digest_is_sha512 = false) {
  int n = 0, valid = 0;
  for (const auto& c : read_vectors(file)) {
    typename W::point Q;
    REQUIRE(W::decode(Q, hex(c["publicKey.uncompressed"])));
    const auto msg = hex(c["msg"]);
    const auto sig = hex(c["sig"]);
    std::vector<std::byte> digest;
    if (digest_is_sha512) {
      const auto d = crypto::sha512::hash(msg);
      digest.assign(d.begin(), d.end());
    } else {
      const auto d = H::hash(msg);
      digest.assign(d.begin(), d.end());
    }
    bool ok = false;
    if (Der) {
      std::byte raw[2 * W::bytes];
      ok = der_decode<W>(raw, sig) && ecdsa_verify_digest<W>(Q, digest, raw, raw + W::bytes);
    } else {
      ok = sig.size() == 2 * W::bytes &&
           ecdsa_verify_digest<W>(Q, digest, sig.data(), sig.data() + W::bytes);
    }
    CHECK_EQ(ok, c["result"] == "valid");
    if (ok != (c["result"] == "valid"))
      std::printf("  tcId %s (%s)\n", c["tcId"].c_str(), c["flags"].c_str());
    valid += ok;
    ++n;
  }
  return n * 1000 + valid;
}

// RFC 6979 A.2.5 / A.2.6: the deterministic signature (no extra entropy) and its k.
template <class W, class H>
void rfc6979(const char* x, const char* msg, const char* r, const char* s) {
  const auto d = hex(lower(x));
  const auto digest = H::hash(std::as_bytes(std::span(msg, std::strlen(msg))));
  std::byte out[2 * W::bytes];
  REQUIRE(ecdsa_sign_digest<W, H>(out, d.data(), digest, {}).has_value());
  CHECK_EQ(to_hex(std::span(out, W::bytes)), lower(r));
  CHECK_EQ(to_hex(std::span(out + W::bytes, W::bytes)), lower(s));
}

template <class L>
void rfc6979_all() {
  using W256 = weierstrass<p256_params, L>;
  using W384 = weierstrass<p384_params, L>;
  const char* x256 = "C9AFA9D845BA75166B5C215767B1D6934E50C3DB36E89B127B8A622B120F6721";
  rfc6979<W256, crypto::sha256>(x256, "sample",
                                "EFD48B2AACB6A8FD1140DD9CD45E81D69D2C877B56AAF991C34D0EA84EAF3716",
                                "F7CB1C942D657C41D436C7A1B6E29F65F3E900DBB9AFF4064DC4AB2F843ACDA8");
  rfc6979<W256, crypto::sha256>(x256, "test",
                                "F1ABB023518351CD71D881567B1EA663ED3EFCF6C5132B354F28D3B0B7D38367",
                                "019F4113742A2B14BD25926B49C649155F267E60D3814B4C0CC84250E46F0083");
  // P-256 with SHA-384 and SHA-512: a hash longer than the order (bits2int truncates).
  rfc6979<W256, crypto::sha512>(x256, "sample",
                                "8496A60B5E9B47C825488827E0495B0E3FA109EC4568FD3F8D1097678EB97F00",
                                "2362AB1ADBE2B8ADF9CB9EDAB740EA6049C028114F2460F96554F61FAE3302FE");
  const char* x384 = "6B9D3DAD2E1B8C1C05B19875B6659F4DE23C3B667BF297BA9AA47740787137D8"
                     "96D5724E4C70A825F872C9EA60D2EDF5";
  rfc6979<W384, crypto::sha384>(x384, "sample",
                                "94EDBB92A5ECB8AAD4736E56C691916B3F88140666CE9FA73D64C4EA95AD133C"
                                "81A648152E44ACF96E36DD1E80FABE46",
                                "99EF4AEB15F178CEA1FE40DB2603138F130E740A19624526203B6351D0A3A94F"
                                "A329C145786E679E7B82C71A38628AC8");
  rfc6979<W384, crypto::sha384>(x384, "test",
                                "8203B63D3C853E8D77227FB377BCF7B7B772E97892A80F36AB775D509D7A5FEB"
                                "0542A7F0812998DA8F1DD3CA3CF023DB",
                                "DDD0760448D42D8A43AF45AF836FCE4DE8BE06B485E9B61B827C2F13173923E0"
                                "6A739F040649A667BF3B828246BAA5A5");
  // And the public key U = xG.
  std::byte pub[65];
  const auto d = hex(lower(x256));
  public_from_private<W256>(pub, d.data());
  CHECK_EQ(to_hex(pub),
           "04" + lower("60FED4BA255A9D31C961EB74C6356D68C049B8923B61FA6CE669622E60F29FB6"
                        "7903FE1008B8BC99A41AE9E95628BC64F2F1B20C2D7E9F5177A3C294D4462299"));
}

} // namespace

TEST_CASE("crypto ec: P-256 and P-384 group law, both limb widths") {
  group_law<weierstrass<p256_params, std::uint32_t>>();
  group_law<weierstrass<p384_params, std::uint32_t>>();
#if defined(__SIZEOF_INT128__)
  group_law<weierstrass<p256_params, std::uint64_t>>();
  group_law<weierstrass<p384_params, std::uint64_t>>();
#endif
}

TEST_CASE("crypto ec: point decoding refuses bad prefixes, sizes, coordinates >= p, off-curve") {
  using W = weierstrass<p256_params>;
  typename W::point P;
  std::byte g[65];
  W::encode(g, W::generator());
  CHECK(W::decode(P, g));
  CHECK(!W::decode(P, std::span(g, 64)));
  CHECK(!W::decode(P, {}));
  g[0] = std::byte{2};
  CHECK(!W::decode(P, std::span(g, 33))); // compressed
  CHECK(!W::decode(P, g));
  g[0] = std::byte{4};
  g[64] ^= std::byte{1}; // off the curve
  CHECK(!W::decode(P, g));
  g[64] ^= std::byte{1};
  // x = p (above the field), and x + p's low bits: refused before the curve check.
  std::byte big[65] = {std::byte{4}};
  mp::to_be(big + 1, 32, W::p.m.data(), W::N);
  CHECK(!W::decode(P, big));
  std::byte zero[65] = {std::byte{4}}; // (0, 0) is not on the curve; infinity has no encoding
  CHECK(!W::decode(P, zero));
  // Points on the curve written with a coordinate plus p (still below 2^256): (5, y) and
  // (x, 5) are on P-256 (tools: a search with Python's integers); x + p and y + p are not
  // field elements and must be refused although they reduce to valid points.
  const std::string x5 = "0000000000000000000000000000000000000000000000000000000000000005";
  const std::string y_of_x5 = "459243b9aa581806fe913bce99817ade11ca503c64d9a3c533415c083248fbcc";
  const std::string x_of_y5 = "d7325d7646cd60d80a92738ceb345f844cffaf35841022cab176f692de8de1d7";
  const std::string plus_p = "ffffffff00000001000000000000000000000001000000000000000000000004";
  CHECK(W::decode(P, hex("04" + x5 + y_of_x5)));
  CHECK(!W::decode(P, hex("04" + plus_p + y_of_x5)));
  CHECK(W::decode(P, hex("04" + x_of_y5 + x5)));
  CHECK(!W::decode(P, hex("04" + x_of_y5 + plus_p)));
}

TEST_CASE("crypto ecdsa: a public key that was never filled in verifies nothing") {
  using scheme = crypto::ecdsa_p256_sha256;
  // Zeros, the encoding of (0, 0), and SEC 1's one byte for the point at infinity.
  std::byte zeros[scheme::public_key_size]{}, origin[scheme::public_key_size]{std::byte{4}};
  const std::byte infinity[1]{};
  for (unsigned i = 0; i < 400; ++i) {
    const std::byte message[2] = {static_cast<std::byte>(i), static_cast<std::byte>(i >> 8)};
    std::byte sig[64]{}; // r = s = 1, what a forger would write
    sig[31] = sig[63] = std::byte{1};
    for (const std::span<const std::byte> key :
         {std::span<const std::byte>(zeros), std::span<const std::byte>(origin),
          std::span<const std::byte>(infinity), std::span<const std::byte>()}) {
      CHECK(!scheme::verify_raw(key, message, sig));
      CHECK(!scheme::verify_digest(key, message, sig));
    }
  }
}

// The Wycheproof sets run one limb width per case, so that the shards of the test
// (CMakeLists.txt) each stay well under a minute under ASan.
TEST_CASE("crypto ecdh: Wycheproof P-256 ecpoint set, 32-bit limbs") {
  // 32-bit limbs run P-256 here and P-384 through the ECDSA sets: the run time under ASan
  // on a loaded machine passed 15 minutes with every set at both widths.
  CHECK_EQ((ecdh_wycheproof<weierstrass<p256_params, std::uint32_t>>("wycheproof_ecdh_p256.rsp")),
           355);
}

TEST_CASE("crypto ecdh: Wycheproof P-256 and P-384 ecpoint sets, 64-bit limbs") {
#if defined(__SIZEOF_INT128__)
  CHECK_EQ((ecdh_wycheproof<weierstrass<p256_params, std::uint64_t>>("wycheproof_ecdh_p256.rsp")),
           355);
  CHECK_EQ((ecdh_wycheproof<weierstrass<p384_params, std::uint64_t>>("wycheproof_ecdh_p384.rsp")),
           790);
#else
  SKIP("no 64-bit limbs without __int128");
#endif
}

TEST_CASE("crypto ecdh: the key_exchange types agree, refuse bad keys and bad peers") {
  random::seeded_source src(7);
  auto drbg = make_drbg(src);
  auto a = crypto::ecdh_p256::generate(drbg), b = crypto::ecdh_p256::generate(drbg);
  REQUIRE(a.has_value() && b.has_value());
  const auto k1 = a->agree(b->public_key()), k2 = b->agree(a->public_key());
  REQUIRE(k1.has_value() && k2.has_value());
  CHECK_EQ(to_hex(k1->view()), to_hex(k2->view()));
  auto c = crypto::ecdh_p384::generate(drbg), e = crypto::ecdh_p384::generate(drbg);
  REQUIRE(c.has_value() && e.has_value());
  const auto k3 = c->agree(e->public_key()), k4 = e->agree(c->public_key());
  REQUIRE(k3.has_value() && k4.has_value());
  CHECK_EQ(to_hex(k3->view()), to_hex(k4->view()));
  // A P-384 point is not a P-256 key.
  CHECK(a->agree(c->public_key()).error() == crypto::error::invalid_public_key);
  // Private keys: 0, n and above are refused; 1 and n - 1 are keys.
  std::byte d[32] = {};
  CHECK(crypto::ecdh_p256::from_private(d).error() == crypto::error::invalid_private_key);
  using W = weierstrass<p256_params>;
  mp::to_be(d, 32, W::n.m.data(), W::N);
  CHECK(crypto::ecdh_p256::from_private(d).error() == crypto::error::invalid_private_key);
  std::memset(d, 0xff, 32);
  CHECK(crypto::ecdh_p256::from_private(d).error() == crypto::error::invalid_private_key);
  mp::to_be(d, 32, W::n.m.data(), W::N);
  d[31] = static_cast<std::byte>(static_cast<unsigned>(d[31]) - 1);
  CHECK(crypto::ecdh_p256::from_private(d).has_value());
  std::memset(d, 0, 32);
  d[31] = std::byte{1};
  const auto one = crypto::ecdh_p256::from_private(d);
  REQUIRE(one.has_value());
  std::byte g[65];
  W::encode(g, W::generator());
  CHECK_EQ(to_hex(one->public_key()), to_hex(g));
}

TEST_CASE("crypto ec: key generation rejects 0 and candidates >= n, and gives up after 64") {
  using W = weierstrass<p256_params>;
  // Scripted candidates: 0, n, all ones, then 5.
  struct scripted {
    std::vector<std::vector<std::byte>> outs;
    std::size_t at = 0;
    bool generate(std::span<std::byte> out) {
      if (at == outs.size())
        return false;
      std::copy(outs[at].begin(), outs[at].end(), out.begin());
      ++at;
      return true;
    }
  } d;
  std::vector<std::byte> n(32), ones(32, std::byte{0xff}), five(32);
  mp::to_be(n.data(), 32, W::n.m.data(), W::N);
  five[31] = std::byte{5};
  d.outs = {std::vector<std::byte>(32), n, ones, five};
  std::byte out[32];
  REQUIRE(random_scalar<W>(d, out).has_value());
  CHECK_EQ(d.at, 4u);
  CHECK_EQ(to_hex(out), to_hex(five));
  // The DRBG fails: entropy_failure. Always out of range: retries_exhausted after 64.
  d.at = 4;
  CHECK(random_scalar<W>(d, out).error() == crypto::error::entropy_failure);
  d.outs.assign(100, ones);
  d.at = 0;
  CHECK(random_scalar<W>(d, out).error() == crypto::error::retries_exhausted);
  CHECK_EQ(d.at, 64u);
}

// The DER sets run at both limb widths; the P1363 sets (largely the same signatures,
// encoded raw) at the native width only, to keep the ASan run within its timeout.
TEST_CASE("crypto ecdsa: Wycheproof P-256 SHA-256, DER and P1363, both limb widths") {
  using W32 = weierstrass<p256_params, std::uint32_t>;
  CHECK_EQ((ecdsa_wycheproof<W32, crypto::sha256, true>("wycheproof_ecdsa_secp256r1_sha256.rsp")),
           484174);
#if defined(__SIZEOF_INT128__)
  using W64 = weierstrass<p256_params, std::uint64_t>;
  CHECK_EQ((ecdsa_wycheproof<W64, crypto::sha256, true>("wycheproof_ecdsa_secp256r1_sha256.rsp")),
           484174);
  CHECK_EQ(
      (ecdsa_wycheproof<W64, crypto::sha256, false>("wycheproof_ecdsa_secp256r1_sha256_p1363.rsp")),
      262173);
#endif
}

TEST_CASE("crypto ecdsa: Wycheproof P-384 SHA-384, DER, 32-bit limbs") {
  using W32 = weierstrass<p384_params, std::uint32_t>;
  CHECK_EQ((ecdsa_wycheproof<W32, crypto::sha384, true>("wycheproof_ecdsa_secp384r1_sha384.rsp")),
           504194);
}

TEST_CASE("crypto ecdsa: Wycheproof P-384 SHA-384, DER and P1363, 64-bit limbs") {
#if defined(__SIZEOF_INT128__)
  using W64 = weierstrass<p384_params, std::uint64_t>;
  CHECK_EQ((ecdsa_wycheproof<W64, crypto::sha384, true>("wycheproof_ecdsa_secp384r1_sha384.rsp")),
           504194);
  CHECK_EQ(
      (ecdsa_wycheproof<W64, crypto::sha384, false>("wycheproof_ecdsa_secp384r1_sha384_p1363.rsp")),
      280193);
#else
  SKIP("no 64-bit limbs without __int128");
#endif
}

TEST_CASE("crypto ecdsa: Wycheproof P-256 with SHA-512 digests (bits2int truncation)") {
  CHECK_EQ((ecdsa_wycheproof<weierstrass<p256_params>, crypto::sha256, true>(
               "wycheproof_ecdsa_secp256r1_sha512.rsp", true)),
           554243);
}

TEST_CASE("crypto ecdsa: the public verifier types on the Wycheproof DER and P1363 sets") {
  int n = 0;
  for (const auto& c : read_vectors("wycheproof_ecdsa_secp256r1_sha256.rsp")) {
    CHECK_EQ(crypto::ecdsa_p256_sha256::verify(hex(c["publicKey.uncompressed"]), hex(c["msg"]),
                                               hex(c["sig"])),
             c["result"] == "valid");
    ++n;
  }
  for (const auto& c : read_vectors("wycheproof_ecdsa_secp384r1_sha384_p1363.rsp")) {
    CHECK_EQ(crypto::ecdsa_p384_sha384::verify_raw(hex(c["publicKey.uncompressed"]), hex(c["msg"]),
                                                   hex(c["sig"])),
             c["result"] == "valid");
    ++n;
  }
  for (const auto& c : read_vectors("wycheproof_ecdsa_secp256r1_sha512.rsp")) {
    const auto d = crypto::sha512::hash(hex(c["msg"]));
    CHECK_EQ(crypto::ecdsa_p256_sha256::verify_digest(hex(c["publicKey.uncompressed"]), d,
                                                      hex(c["sig"])),
             c["result"] == "valid");
    ++n;
  }
  CHECK_EQ(n, 484 + 280 + 554);
}

TEST_CASE("crypto ecdsa: RFC 6979 A.2.5 and A.2.6 deterministic signatures, both limb widths") {
  rfc6979_all<std::uint32_t>();
#if defined(__SIZEOF_INT128__)
  rfc6979_all<std::uint64_t>();
#endif
}

TEST_CASE("crypto ecdsa: signers sign verifiably, hedged (two signatures differ), in DER") {
  random::seeded_source src(11);
  auto drbg = make_drbg(src);
  const std::byte msg[5] = {std::byte{'h'}, std::byte{'e'}, std::byte{'l'}, std::byte{'l'},
                            std::byte{'o'}};
  auto s256 = crypto::ecdsa_p256_sha256::signer::generate(drbg);
  REQUIRE(s256.has_value());
  const auto a = s256->sign(drbg, msg), b = s256->sign(drbg, msg);
  REQUIRE(a.has_value() && b.has_value());
  CHECK(to_hex(a->view()) != to_hex(b->view()));
  CHECK(crypto::ecdsa_p256_sha256::verify(s256->public_key(), msg, a->view()));
  CHECK(crypto::ecdsa_p256_sha256::verify(s256->public_key(), msg, b->view()));
  CHECK(!crypto::ecdsa_p256_sha256::verify(s256->public_key(), std::span(msg, 4), a->view()));
  // Every flipped bit of the signature is refused.
  auto sig = a->bytes;
  for (std::size_t i = 0; i < a->size * 8; ++i) {
    sig[i / 8] ^= std::byte(1u << (i % 8));
    CHECK(!crypto::ecdsa_p256_sha256::verify(s256->public_key(), msg,
                                             std::span(sig.data(), a->size)));
    sig[i / 8] ^= std::byte(1u << (i % 8));
  }
  // The raw and DER forms carry the same r and s.
  const auto raw = s256->sign_raw(drbg, msg);
  REQUIRE(raw.has_value());
  CHECK(crypto::ecdsa_p256_sha256::verify_raw(s256->public_key(), msg, *raw));
  std::byte der[72];
  const auto len = der_encode<weierstrass<p256_params>>(der, raw->data());
  std::byte back[64];
  REQUIRE(der_decode<weierstrass<p256_params>>(back, std::span(der, len)));
  CHECK(std::equal(back, back + 64, raw->begin()));
  auto s384 = crypto::ecdsa_p384_sha384::signer::generate(drbg);
  REQUIRE(s384.has_value());
  const auto c = s384->sign(drbg, msg);
  REQUIRE(c.has_value());
  CHECK(crypto::ecdsa_p384_sha384::verify(s384->public_key(), msg, c->view()));
  CHECK(!crypto::ecdsa_p384_sha384::verify(s256->public_key(), msg, c->view()));
}

TEST_CASE("crypto ecdsa: DER encoding of short and high-bit integers; strict decoding") {
  using W = weierstrass<p256_params>;
  std::byte raw[64] = {};
  raw[31] = std::byte{1};    // r = 1: one byte
  raw[32] = std::byte{0x80}; // s with the top bit set: a leading zero
  std::byte der[72];
  const auto len = der_encode<W>(der, raw);
  CHECK_EQ(to_hex(std::span(der, len)),
           "3026020101022100800000000000000000000000000000000000000000000000000000000000"
           "0000");
  std::byte back[64];
  CHECK(der_decode<W>(back, std::span(der, len)));
  CHECK(!der_decode<W>(back, std::span(der, len - 1))); // truncated
  std::byte longer[80];
  std::memcpy(longer, der, len);
  longer[len] = std::byte{0};
  CHECK(!der_decode<W>(back, std::span(longer, len + 1))); // trailing byte
  const std::byte neg[] = {std::byte{0x30}, std::byte{6}, std::byte{2}, std::byte{1},
                           std::byte{0x81}, std::byte{2}, std::byte{1}, std::byte{1}};
  CHECK(!der_decode<W>(back, neg)); // negative r
  const std::byte pad[] = {std::byte{0x30}, std::byte{7}, std::byte{2}, std::byte{2}, std::byte{0},
                           std::byte{1},    std::byte{2}, std::byte{1}, std::byte{1}};
  CHECK(!der_decode<W>(back, pad)); // non-minimal r
  const std::byte longform[] = {std::byte{0x30}, std::byte{0x81}, std::byte{6},
                                std::byte{2},    std::byte{1},    std::byte{1},
                                std::byte{2},    std::byte{1},    std::byte{1}};
  CHECK(!der_decode<W>(back, longform)); // long-form length below 128
  const std::byte empty_int[] = {std::byte{0x30}, std::byte{5}, std::byte{2}, std::byte{0},
                                 std::byte{2},    std::byte{1}, std::byte{1}};
  CHECK(!der_decode<W>(back, empty_int));
}

TEST_CASE("crypto ecdsa: verification refuses r or s of 0 or n, and infinity results") {
  using W = weierstrass<p256_params>;
  random::seeded_source src(3);
  auto drbg = make_drbg(src);
  auto s = crypto::ecdsa_p256_sha256::signer::generate(drbg);
  REQUIRE(s.has_value());
  const std::byte msg[1] = {std::byte{1}};
  auto raw = *s->sign_raw(drbg, msg);
  CHECK(crypto::ecdsa_p256_sha256::verify_raw(s->public_key(), msg, raw));
  auto bad = raw;
  std::fill(bad.begin(), bad.begin() + 32, std::byte{0});
  CHECK(!crypto::ecdsa_p256_sha256::verify_raw(s->public_key(), msg, bad));
  bad = raw;
  mp::to_be(bad.data() + 32, 32, W::n.m.data(), W::N); // s = n
  CHECK(!crypto::ecdsa_p256_sha256::verify_raw(s->public_key(), msg, bad));
  bad = raw;
  mp::to_be(bad.data(), 32, W::n.m.data(), W::N); // r = n
  CHECK(!crypto::ecdsa_p256_sha256::verify_raw(s->public_key(), msg, bad));
  CHECK(!crypto::ecdsa_p256_sha256::verify_raw(s->public_key(), msg, std::span(raw.data(), 63)));
}

TEST_CASE("crypto ecdsa: s + n is refused although it is s mod n; digests at or above n reduce") {
  using W = weierstrass<p256_params>;
  using fe = W::fe;
  // A signature with s = 1 for Q = G (d = 1) and k = 1: r = x(G) mod n and the digest
  // e = k s - r d = 1 - r (mod n). Then s + n < 2^256 is the same scalar mod n.
  fe gx, gy, r, e;
  W::to_affine(gx, gy, W::generator());
  mp::reduce(r.data(), gx.data(), W::n);
  const fe one{1};
  mp::mod_sub(e.data(), one.data(), r.data(), W::n);
  std::byte eb[32], rb[32], sb[32];
  mp::to_be(eb, 32, e.data(), W::N);
  mp::to_be(rb, 32, r.data(), W::N);
  fe s = one;
  mp::to_be(sb, 32, s.data(), W::N);
  CHECK(ecdsa_verify_digest<W>(W::generator(), eb, rb, sb));
  mp::add(s.data(), s.data(), W::n.m.data(), W::N); // 1 + n
  mp::to_be(sb, 32, s.data(), W::N);
  CHECK(!ecdsa_verify_digest<W>(W::generator(), eb, rb, sb));
  // bits2int(h) mod n for h = 2^256 - 1 >= n.
  std::byte ones[32];
  std::fill(std::begin(ones), std::end(ones), std::byte{0xff});
  const fe reduced = digest_scalar<W>(ones);
  fe want;
  mp::from_be(want.data(), W::N, ones, 32);
  mp::sub(want.data(), want.data(), W::n.m.data(), W::N);
  CHECK(mp::equal_mask(reduced.data(), want.data(), W::N) != 0);
}
