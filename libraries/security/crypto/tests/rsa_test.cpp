// RSA verification (RFC 8017) with both limb widths: the Wycheproof PKCS#1 v1.5 sets
// (2048, 3072 and 4096 bits; padding, ASN.1 and hash substitutions; e = 3 keys) and PSS
// sets (salt lengths 0, 20, 28, 32, 48 and 64 with SHA-256/384/512), and the key and
// signature limits.
#include "vectors.hpp"
#include <algorithm>
#include <cstdint>
#include <vtr/crypto/detail/rsa.hpp>
#include <vtr/crypto/rsa.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::crypto::detail;
using namespace vtr::crypto::testing;

namespace {

template <class H>
std::vector<std::byte> digest_of(const std::vector<std::byte>& m) {
  const auto d = H::hash(m);
  return {d.begin(), d.end()};
}

// Returns cases * 1000 + accepted.
template <class H, class L>
int pkcs1_file(const char* file) {
  int n = 0, accepted = 0;
  for (const auto& c : read_vectors(file)) {
    const auto mod = hex(c["publicKey.modulus"]), e = hex(c["publicKey.publicExponent"]);
    const auto msg = hex(c["msg"]), sig = hex(c["sig"]);
    const bool ok = rsa_pkcs1_verify_digest<H, L>(mod, e, digest_of<H>(msg), sig);
    // valid: accepted; invalid: refused; acceptable (a DigestInfo without NULL): refused.
    CHECK_EQ(ok, c["result"] == "valid");
    CHECK_EQ(crypto::rsa_pkcs1<H>::verify({mod, e}, msg, sig), ok);
    accepted += ok;
    ++n;
  }
  return n * 1000 + accepted;
}

template <class L>
void pkcs1_all() {
  CHECK_EQ((pkcs1_file<crypto::sha256, L>("wycheproof_rsa_signature_2048_sha256.rsp")), 259009);
  CHECK_EQ((pkcs1_file<crypto::sha384, L>("wycheproof_rsa_signature_2048_sha384.rsp")), 258007);
  CHECK_EQ((pkcs1_file<crypto::sha256, L>("wycheproof_rsa_signature_3072_sha256.rsp")), 259008);
  CHECK_EQ((pkcs1_file<crypto::sha512, L>("wycheproof_rsa_signature_4096_sha512.rsp")), 259007);
}

template <class H, class L>
bool pss_case(const vector_case& c) {
  const auto mod = hex(c["publicKey.modulus"]), e = hex(c["publicKey.publicExponent"]);
  const auto msg = hex(c["msg"]), sig = hex(c["sig"]);
  const auto salt = static_cast<std::size_t>(std::stoul(c["sLen"]));
  const bool ok = rsa_pss_verify_digest<H, L>(mod, e, digest_of<H>(msg), sig, salt);
  CHECK_EQ(crypto::rsa_pss<H>::verify_digest({mod, e}, digest_of<H>(msg), sig, salt), ok);
  if (salt == H::digest_size)
    CHECK_EQ(crypto::rsa_pss<H>::verify({mod, e}, msg, sig), ok);
  return ok;
}

// Cases whose hash and MGF1 hash are SHA-256, SHA-384 or SHA-512 and the same; others
// (SHA-1, SHA-224, distinct MGF hashes) are not expressible and are skipped. Returns
// cases run * 1000 + accepted.
template <class L>
int pss_file(const char* file) {
  int n = 0, accepted = 0;
  for (const auto& c : read_vectors(file)) {
    if (c["sha"] != c["mgfSha"])
      continue;
    bool ok;
    if (c["sha"] == "SHA-256")
      ok = pss_case<crypto::sha256, L>(c);
    else if (c["sha"] == "SHA-384")
      ok = pss_case<crypto::sha384, L>(c);
    else if (c["sha"] == "SHA-512")
      ok = pss_case<crypto::sha512, L>(c);
    else
      continue;
    CHECK_EQ(ok, c["result"] == "valid");
    if (ok != (c["result"] == "valid"))
      std::printf("  %s tcId %s (%s)\n", file, c["tcId"].c_str(), c["flags"].c_str());
    accepted += ok;
    ++n;
  }
  return n * 1000 + accepted;
}

template <class L>
void pss_all() {
  CHECK_EQ(pss_file<L>("wycheproof_rsa_pss_2048_sha256_mgf1_32.rsp"), 108063);
  CHECK_EQ(pss_file<L>("wycheproof_rsa_pss_2048_sha256_mgf1_0.rsp"), 103061);
  CHECK_EQ(pss_file<L>("wycheproof_rsa_pss_2048_sha384_mgf1_48.rsp"), 141095);
  CHECK_EQ(pss_file<L>("wycheproof_rsa_pss_3072_sha256_mgf1_32.rsp"), 108063);
  CHECK_EQ(pss_file<L>("wycheproof_rsa_pss_4096_sha512_mgf1_64.rsp"), 179132);
  CHECK_EQ(pss_file<L>("wycheproof_rsa_pss_misc.rsp"), 18018);
}

} // namespace

// The Wycheproof sets run one limb width per case, so that the shards of the test
// (CMakeLists.txt) each stay well under a minute under ASan.
TEST_CASE("crypto rsa: Wycheproof PKCS#1 v1.5, 2048 to 4096 bits, 32-bit limbs") {
  pkcs1_all<std::uint32_t>();
}

TEST_CASE("crypto rsa: Wycheproof PKCS#1 v1.5, 2048 to 4096 bits, 64-bit limbs") {
#if defined(__SIZEOF_INT128__)
  pkcs1_all<std::uint64_t>();
#else
  SKIP("no 64-bit limbs without __int128");
#endif
}

TEST_CASE("crypto rsa: Wycheproof PSS with MGF1, salts 0 to 64, 32-bit limbs") {
  pss_all<std::uint32_t>();
}

TEST_CASE("crypto rsa: Wycheproof PSS with MGF1, salts 0 to 64, 64-bit limbs") {
#if defined(__SIZEOF_INT128__)
  pss_all<std::uint64_t>();
#else
  SKIP("no 64-bit limbs without __int128");
#endif
}

TEST_CASE("crypto rsa: keys outside 2048 to 4096 bits, even moduli and bad exponents refused") {
  // Take a valid case and vary the key around it.
  const auto cs = read_vectors("wycheproof_rsa_signature_2048_sha256.rsp");
  REQUIRE(!cs.empty());
  const auto& c = cs.front();
  REQUIRE(c["result"] == "valid");
  auto mod = hex(c["publicKey.modulus"]);
  const auto e = hex(c["publicKey.publicExponent"]), msg = hex(c["msg"]), sig = hex(c["sig"]);
  using V = crypto::rsa_pkcs1_sha256;
  CHECK(V::verify({mod, e}, msg, sig));
  // Extra leading zeros on the modulus and exponent are ignored.
  auto padded = mod;
  padded.insert(padded.begin(), 3, std::byte{0});
  auto e_padded = e;
  e_padded.insert(e_padded.begin(), 2, std::byte{0});
  CHECK(V::verify({padded, e_padded}, msg, sig));
  // The signature must be exactly the modulus length.
  auto longer = sig;
  longer.insert(longer.begin(), std::byte{0});
  CHECK(!V::verify({mod, e}, msg, longer));
  CHECK(!V::verify({mod, e}, msg, std::span(sig).subspan(1)));
  // Even exponent, e = 1, e of 9 bytes, empty.
  const std::byte e2[] = {std::byte{1}, std::byte{0}, std::byte{0}};
  const std::byte e1[] = {std::byte{1}};
  const std::byte e9[9] = {std::byte{1}, {}, {}, {}, {}, {}, {}, {}, std::byte{1}};
  CHECK(!V::verify({mod, e2}, msg, sig));
  CHECK(!V::verify({mod, e1}, msg, sig));
  CHECK(!V::verify({mod, e9}, msg, sig));
  CHECK(!V::verify({mod, {}}, msg, sig));
  // An even modulus; a 2047-bit one (the top bit cleared); a 4097-bit one; empty.
  auto even = mod;
  even.back() &= std::byte{0xfe};
  CHECK(!V::verify({even, e}, msg, sig));
  auto small = mod;
  small[1] = std::byte{0x7f}; // modulus[0] is the DER leading zero
  CHECK(!V::verify({small, e}, msg, std::span(sig)));
  std::vector<std::byte> huge(513, std::byte{0xff});
  huge[0] = std::byte{1};
  std::vector<std::byte> huge_sig(513, std::byte{0});
  CHECK(!V::verify({huge, e}, msg, huge_sig));
  CHECK(!V::verify({{}, e}, msg, sig));
  // A signature equal to the modulus (not below it).
  const auto stripped = strip_zeros(mod);
  CHECK(!V::verify({mod, e}, msg, stripped));
}

TEST_CASE("crypto rsa: PSS with a 4096-bit modulus; a wrong salt length or digest is refused") {
  const auto cs = read_vectors("wycheproof_rsa_pss_4096_sha512_mgf1_64.rsp");
  REQUIRE(!cs.empty());
  const auto& c = cs.front();
  REQUIRE(c["result"] == "valid");
  const auto mod = hex(c["publicKey.modulus"]), e = hex(c["publicKey.publicExponent"]);
  const auto msg = hex(c["msg"]), sig = hex(c["sig"]);
  CHECK(crypto::rsa_pss_sha512::verify({mod, e}, msg, sig));
  CHECK(!crypto::rsa_pss_sha512::verify_digest({mod, e}, digest_of<crypto::sha512>(msg), sig, 63));
  CHECK(!crypto::rsa_pss_sha512::verify_digest({mod, e}, digest_of<crypto::sha256>(msg), sig, 64));
}

// Review P10C-3 and P10C-14 (M16): the salt length is the caller's; emLen < hLen + sLen + 2
// must hold without the sum wrapping. tools/crypto-vectors/rsa_pss_salt.py.
TEST_CASE("crypto rsa: PSS salt lengths at the largest the key allows and beyond") {
  const auto cs = read_vectors("rsa_pss_salt.rsp");
  REQUIRE(cs.size() == 2u);
  for (const auto& c : cs) {
    const auto mod = hex(c["N"]), e = hex(c["E"]), msg = hex(c["MSG"]), sig = hex(c["SIG"]);
    const auto d = digest_of<crypto::sha256>(msg);
    const std::size_t salt = std::stoul(c["SALT"]);
    using V = crypto::rsa_pss_sha256;
    if (c["NAME"] == "salt_max") {
      CHECK_EQ(salt, 222u); // emLen 256 - hLen 32 - 2
      CHECK(V::verify_digest({mod, e}, d, sig, salt));
      CHECK(!V::verify_digest({mod, e}, d, sig, salt + 1));
      CHECK(!V::verify_digest({mod, e}, d, sig, salt - 1));
    } else {
      // DB unmasks to zeros and H begins 0x01: a wrapped sum reads SIZE_MAX bytes of salt.
      for (const std::size_t s : {SIZE_MAX, SIZE_MAX - 1, SIZE_MAX - 33, std::size_t{223}})
        CHECK(!V::verify_digest({mod, e}, d, sig, s));
      CHECK(!(rsa_pss_verify_digest<crypto::sha256, std::uint32_t>(mod, e, d, sig, SIZE_MAX)));
    }
  }
}

TEST_CASE("crypto rsa: crafted signatures that only the key and encoding checks refuse") {
  // tools/crypto-vectors/rsa_crafted.py: prime moduli, so the signatures are computable.
  // Each would verify without the check named; the PSS control shows the key works.
  const auto cs = read_vectors("rsa_crafted.rsp");
  REQUIRE(cs.size() == 4u);
  for (const auto& c : cs) {
    const auto mod = hex(c["N"]), e = hex(c["E"]), msg = hex(c["MSG"]), sig = hex(c["SIG"]);
    const bool ok = c["KIND"] == "pss" ? crypto::rsa_pss_sha256::verify({mod, e}, msg, sig)
                                       : crypto::rsa_pkcs1_sha256::verify({mod, e}, msg, sig);
    CHECK_EQ(ok, c["NAME"] == "pss_control");
  }
  // e = 1: the encoded message is its own signature.
  const auto& c = cs.front();
  const auto mod = hex(c["N"]), msg = hex(c["MSG"]);
  const auto d = crypto::sha256::hash(msg);
  std::vector<std::byte> em(mod.size(), std::byte{0xff});
  em[0] = std::byte{0};
  em[1] = std::byte{1};
  constexpr auto& prefix = digest_info<crypto::sha256>::prefix;
  const std::size_t t = std::size(prefix) + d.size();
  em[em.size() - t - 1] = std::byte{0};
  for (std::size_t i = 0; i < std::size(prefix); ++i)
    em[em.size() - t + i] = std::byte{prefix[i]};
  std::copy(d.begin(), d.end(), em.end() - static_cast<std::ptrdiff_t>(d.size()));
  const std::byte e1[] = {std::byte{1}}, e3[] = {std::byte{3}};
  CHECK(!crypto::rsa_pkcs1_sha256::verify({mod, e1}, msg, em));
  CHECK(!crypto::rsa_pkcs1_sha256::verify({mod, e3}, msg, em)); // and it is no e = 3 signature
}
