// ChaCha20, Poly1305 and ChaCha20-Poly1305 against RFC 8439's examples, the Wycheproof
// set and Poly1305 edge cases generated with OpenSSL (tools/crypto-vectors), plus the
// AEAD contract: in-place use, refused sizes, nothing written on a failed tag.
#include "vectors.hpp"
#include <cstring>
#include <string>
#include <vtr/crypto/chacha20_poly1305.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::crypto::testing;

namespace {
template <std::size_t N>
std::span<const std::byte, N> fixed(const std::vector<std::byte>& v) {
  return std::span<const std::byte, N>(v.data(), N);
}
} // namespace

TEST_CASE("crypto: chacha20 block function RFC 8439 2.3.2") {
  std::vector<std::byte> key(32);
  for (int i = 0; i < 32; ++i)
    key[i] = static_cast<std::byte>(i);
  const auto nonce = hex("000000090000004a00000000");
  std::byte out[64];
  crypto::chacha20_block(fixed<32>(key), fixed<12>(nonce), 1, out);
  CHECK_EQ(to_hex(out), "10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4e"
                        "d2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e");
}

TEST_CASE("crypto: chacha20 encryption RFC 8439 2.4.2") {
  std::vector<std::byte> key(32);
  for (int i = 0; i < 32; ++i)
    key[i] = static_cast<std::byte>(i);
  const auto nonce = hex("000000000000004a00000000");
  const std::string text =
      "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the "
      "future, sunscreen would be it.";
  std::vector<std::byte> out(text.size());
  crypto::chacha20_xor(fixed<32>(key), fixed<12>(nonce), 1, std::as_bytes(std::span(text)), out);
  CHECK_EQ(to_hex(out),
           "6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0bf91b65c5524733ab"
           "8f593dabcd62b3571639d624e65152ab8f530c359f0861d807ca0dbf500d6a6156a38e088a22b65e"
           "52bc514d16ccf806818ce91ab77937365af90bbf74a35be6b40b8eedf2785e42874d");
}

TEST_CASE("crypto: poly1305 RFC 8439 2.5.2") {
  const auto key = hex("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b");
  const std::string msg = "Cryptographic Forum Research Group";
  crypto::poly1305 p(fixed<32>(key));
  p.update(std::as_bytes(std::span(msg)));
  CHECK_EQ(to_hex(p.finish()), "a8061dc1305136c6c22b8baf0c0127a9");
}

TEST_CASE("crypto: poly1305 edge cases against OpenSSL, whole and split input") {
  std::size_t n = 0;
  for (const auto& c : read_vectors("poly1305_edges.rsp")) {
    if (!c.has("Tag"))
      continue;
    const auto key = hex(c["Key"]), msg = hex(c["Msg"]);
    crypto::poly1305 whole(fixed<32>(key));
    whole.update(msg);
    CHECK_EQ(to_hex(whole.finish()), c["Tag"]);
    // The same in odd-sized pieces (partial blocks completed across updates).
    crypto::poly1305 parts(fixed<32>(key));
    for (std::size_t off = 0; off < msg.size(); off += 7)
      parts.update(std::span(msg).subspan(off, std::min<std::size_t>(7, msg.size() - off)));
    CHECK_EQ(to_hex(parts.finish()), c["Tag"]);
    ++n;
  }
  CHECK_EQ(n, 150u);
}

TEST_CASE("crypto: chacha20-poly1305 Wycheproof set, seal and open") {
  std::size_t n = 0, other_nonce = 0;
  for (const auto& c : read_vectors("wycheproof_chacha20_poly1305.rsp")) {
    if (!c.has("tcId"))
      continue;
    ++n;
    const auto key = hex(c["key"]), iv = hex(c["iv"]), aad = hex(c["aad"]), msg = hex(c["msg"]),
               ct = hex(c["ct"]), tag = hex(c["tag"]);
    const bool valid = c["result"] == "valid";
    if (iv.size() != 12) {
      // The type takes only 96-bit nonces: these cases cannot be expressed. Wycheproof
      // marks them invalid.
      CHECK(!valid);
      ++other_nonce;
      continue;
    }
    const crypto::chacha20_poly1305 a(fixed<32>(key));
    std::vector<std::byte> sealed(ct);
    sealed.insert(sealed.end(), tag.begin(), tag.end());
    std::vector<std::byte> plain(msg.size(), std::byte{0xa5});
    const bool opened = a.open(fixed<12>(iv), aad, sealed, plain);
    CHECK_EQ(opened, valid);
    if (valid) {
      CHECK(plain == msg);
      std::vector<std::byte> out(msg.size() + 16);
      CHECK(a.seal(fixed<12>(iv), aad, msg, out));
      CHECK(out == sealed);
    } else {
      // Nothing written on a failed tag.
      bool untouched = true;
      for (auto b : plain)
        untouched &= b == std::byte{0xa5};
      CHECK(untouched);
    }
  }
  CHECK_EQ(n, 325u);
  CHECK(other_nonce > 0);
}

TEST_CASE("crypto: chacha20-poly1305 seals and opens in place") {
  const auto key = hex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
  const auto iv = hex("070000004041424344454647");
  const auto aad = hex("50515253c0c1c2c3c4c5c6c7");
  const crypto::chacha20_poly1305 a(fixed<32>(key));
  for (std::size_t len : {0u, 1u, 63u, 64u, 65u, 1000u}) {
    std::vector<std::byte> msg(len);
    for (std::size_t i = 0; i < len; ++i)
      msg[i] = static_cast<std::byte>(i * 13);
    std::vector<std::byte> copy(len + 16);
    REQUIRE(a.seal(fixed<12>(iv), aad, msg, copy));
    std::vector<std::byte> buf(msg);
    buf.resize(len + 16);
    REQUIRE(a.seal(fixed<12>(iv), aad, std::span(buf).first(len), buf));
    CHECK(buf == copy);
    REQUIRE(a.open(fixed<12>(iv), aad, buf, std::span(buf).first(len)));
    CHECK(std::equal(msg.begin(), msg.end(), buf.begin()));
  }
}

TEST_CASE("crypto: chacha20-poly1305 refuses wrong sizes and any changed bit") {
  const auto key = hex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
  const auto iv = hex("070000004041424344454647");
  const crypto::chacha20_poly1305 a(fixed<32>(key));
  std::vector<std::byte> msg(40, std::byte{7}), aad(5, std::byte{1});
  std::vector<std::byte> out(56);
  CHECK(!a.seal(fixed<12>(iv), aad, msg, std::span(out).first(55)));
  std::vector<std::byte> too_big(57);
  CHECK(!a.seal(fixed<12>(iv), aad, msg, too_big));
  REQUIRE(a.seal(fixed<12>(iv), aad, msg, out));
  std::vector<std::byte> plain(40);
  CHECK(!a.open(fixed<12>(iv), aad, std::span(out).first(15), std::span(plain).first(0)));
  CHECK(!a.open(fixed<12>(iv), aad, out, std::span(plain).first(39)));
  // Every bit of ciphertext, tag and aad matters.
  for (std::size_t i = 0; i < out.size(); ++i) {
    out[i] ^= std::byte{0x10};
    CHECK(!a.open(fixed<12>(iv), aad, out, plain));
    out[i] ^= std::byte{0x10};
  }
  for (std::size_t i = 0; i < aad.size(); ++i) {
    aad[i] ^= std::byte{1};
    CHECK(!a.open(fixed<12>(iv), aad, out, plain));
    aad[i] ^= std::byte{1};
  }
  auto iv2 = iv;
  iv2[11] ^= std::byte{1};
  CHECK(!a.open(fixed<12>(iv2), aad, out, plain));
  CHECK(a.open(fixed<12>(iv), aad, out, plain));
  CHECK(plain == msg);
}
