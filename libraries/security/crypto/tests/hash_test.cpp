// SHA-2, HMAC and HKDF against NIST's CAVP files and the Wycheproof sets
// (tests/vectors/), plus the incremental-use properties the TLS transcript relies on.
#include "vectors.hpp"
#include <cstring>
#include <string>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::crypto::testing;

namespace {

template <class H>
std::string hash_hex(std::span<const std::byte> m) {
  return to_hex(H::hash(m));
}

// CAVP ShortMsg/LongMsg: `Len` is in bits (all multiples of 8 here); Len = 0 carries a
// placeholder "00" message.
template <class H>
std::size_t check_messages(const std::string& file) {
  const auto cases = read_vectors(file);
  std::size_t n = 0;
  for (const auto& c : cases) {
    if (!c.has("Len"))
      continue;
    auto msg = hex(c["Msg"]);
    msg.resize(std::stoul(c["Len"]) / 8);
    CHECK_EQ(hash_hex<H>(msg), c["MD"]);
    ++n;
  }
  return n;
}

// CAVP Monte Carlo (SHAVS 6.4): 100 checkpoints of 1000 chained hashes each.
template <class H>
std::size_t check_monte(const std::string& file) {
  const auto cases = read_vectors(file);
  REQUIRE(!cases.empty());
  std::vector<std::byte> seed = hex(cases[0]["Seed"]);
  std::size_t n = 0;
  for (const auto& c : cases) {
    if (!c.has("MD"))
      continue;
    std::vector<std::byte> md[3] = {seed, seed, seed};
    for (int i = 3; i < 1003; ++i) {
      H h;
      h.update(md[0]);
      h.update(md[1]);
      h.update(md[2]);
      const auto d = h.finish();
      md[0] = md[1];
      md[1] = md[2];
      md[2].assign(d.begin(), d.end());
    }
    seed = md[2];
    CHECK_EQ(to_hex(seed), c["MD"]);
    ++n;
  }
  return n;
}

// Splitting the input anywhere, or feeding it a byte at a time, gives the one-shot digest.
template <class H>
void check_incremental() {
  std::vector<std::byte> m(3 * H::block_size + 17);
  for (std::size_t i = 0; i < m.size(); ++i)
    m[i] = static_cast<std::byte>(i * 7 + 3);
  const auto whole = H::hash(m);
  for (std::size_t cut = 0; cut <= m.size(); ++cut) {
    H h;
    h.update(std::span(m).first(cut));
    h.update(std::span(m).subspan(cut));
    CHECK(h.finish() == whole);
  }
  H bytewise;
  for (auto b : m)
    bytewise.update(std::span(&b, 1));
  CHECK(bytewise.finish() == whole);
}

// finish() does not end the hash: reading a running transcript and continuing gives the
// digest of the whole, and a copy forks it.
template <class H>
void check_continue() {
  const std::string a(150, 'a'), b(77, 'b');
  const auto as = std::as_bytes(std::span(a)), bs = std::as_bytes(std::span(b));
  H h;
  h.update(as);
  const auto mid = h.finish();
  CHECK(mid == H::hash(as));
  H fork = h;
  h.update(bs);
  std::vector<std::byte> ab(as.begin(), as.end());
  ab.insert(ab.end(), bs.begin(), bs.end());
  CHECK(h.finish() == H::hash(ab));
  CHECK(fork.finish() == mid);
}

} // namespace

TEST_CASE("crypto: sha-256 FIPS 180-4 examples") {
  using crypto::sha256;
  CHECK_EQ(hash_hex<sha256>({}),
           "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  const std::string abc = "abc";
  CHECK_EQ(hash_hex<sha256>(std::as_bytes(std::span(abc))),
           "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  const std::string million(1000000, 'a');
  CHECK_EQ(hash_hex<sha256>(std::as_bytes(std::span(million))),
           "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE("crypto: sha-512 and sha-384 FIPS 180-4 examples") {
  const std::string abc = "abc";
  CHECK_EQ(hash_hex<crypto::sha512>(std::as_bytes(std::span(abc))),
           "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
           "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
  CHECK_EQ(hash_hex<crypto::sha384>(std::as_bytes(std::span(abc))),
           "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed"
           "8086072ba1e7cc2358baeca134c825a7");
  const std::string million(1000000, 'a');
  CHECK_EQ(hash_hex<crypto::sha512>(std::as_bytes(std::span(million))),
           "e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973eb"
           "de0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b");
}

TEST_CASE("crypto: sha-256 CAVP short, long and Monte Carlo messages") {
  CHECK_EQ(check_messages<crypto::sha256>("SHA256ShortMsg.rsp"), 65u);
  CHECK_EQ(check_messages<crypto::sha256>("SHA256LongMsg.rsp"), 64u);
  CHECK_EQ(check_monte<crypto::sha256>("SHA256Monte.rsp"), 100u);
}

TEST_CASE("crypto: sha-384 CAVP short, long and Monte Carlo messages") {
  CHECK_EQ(check_messages<crypto::sha384>("SHA384ShortMsg.rsp"), 129u);
  CHECK_EQ(check_messages<crypto::sha384>("SHA384LongMsg.rsp"), 32u);
  CHECK_EQ(check_monte<crypto::sha384>("SHA384Monte.rsp"), 100u);
}

TEST_CASE("crypto: sha-512 CAVP short, long and Monte Carlo messages") {
  CHECK_EQ(check_messages<crypto::sha512>("SHA512ShortMsg.rsp"), 129u);
  CHECK_EQ(check_messages<crypto::sha512>("SHA512LongMsg.rsp"), 32u);
  CHECK_EQ(check_monte<crypto::sha512>("SHA512Monte.rsp"), 100u);
}

TEST_CASE("crypto: sha-2 incremental input split anywhere matches one shot") {
  check_incremental<crypto::sha256>();
  check_incremental<crypto::sha384>();
  check_incremental<crypto::sha512>();
}

TEST_CASE("crypto: sha-2 finish reads a running hash, which continues and forks") {
  check_continue<crypto::sha256>();
  check_continue<crypto::sha384>();
  check_continue<crypto::sha512>();
}

TEST_CASE("crypto: sha-2 padding at every length around the block boundary") {
  // Lengths where the 0x80 and the length field just fit, or spill into a second block;
  // checked against the bytewise digest of a message built the other way.
  for (std::size_t len : {55u, 56u, 63u, 64u, 65u, 111u, 112u, 119u, 120u, 127u, 128u, 129u}) {
    std::vector<std::byte> m(len, std::byte{0x61});
    crypto::sha256 a;
    crypto::sha512 b;
    for (auto x : m) {
      a.update(std::span(&x, 1));
      b.update(std::span(&x, 1));
    }
    CHECK(a.finish() == crypto::sha256::hash(m));
    CHECK(b.finish() == crypto::sha512::hash(m));
  }
  // An independent reference for the boundary: 56 and 112 'a's (computed with
  // Python's hashlib, 2026-12-11).
  const std::string a56(56, 'a'), a112(112, 'a');
  CHECK_EQ(hash_hex<crypto::sha256>(std::as_bytes(std::span(a56))),
           "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a");
  CHECK_EQ(hash_hex<crypto::sha512>(std::as_bytes(std::span(a112))),
           "c01d080efd492776a1c43bd23dd99d0a2e626d481e16782e75d54c2503b5dc32"
           "bd05f0f1ba33e568b88fd2d970929b719ecbb152f58f130a407c8830604b70ca");
}

TEST_CASE("crypto: hmac CAVP for sha-256, sha-384 and sha-512") {
  const auto cases = read_vectors("HMAC.rsp");
  std::size_t n = 0;
  for (const auto& c : cases) {
    if (!c.has("Mac"))
      continue;
    const auto key = hex(c["Key"]), msg = hex(c["Msg"]);
    const std::size_t t = std::stoul(c["Tlen"]);
    const std::string want = c["Mac"];
    std::string got;
    const std::string l = c["L"]; // the group line [L=32] names the hash by its length
    if (l == "32")
      got = to_hex(crypto::hmac<crypto::sha256>::mac(key, msg));
    else if (l == "48")
      got = to_hex(crypto::hmac<crypto::sha384>::mac(key, msg));
    else if (l == "64")
      got = to_hex(crypto::hmac<crypto::sha512>::mac(key, msg));
    REQUIRE(!got.empty());
    CHECK_EQ(got.substr(0, 2 * t), want);
    ++n;
  }
  CHECK_EQ(n, 900u);
}

namespace {
template <class H>
std::size_t check_wycheproof_hmac(const std::string& file) {
  std::size_t n = 0;
  for (const auto& c : read_vectors(file)) {
    if (!c.has("tcId"))
      continue;
    const auto tag = crypto::hmac<H>::mac(hex(c["key"]), hex(c["msg"]));
    const auto want = hex(c["tag"]);
    const std::size_t bytes = std::stoul(c["tagSize"]) / 8;
    REQUIRE(want.size() == bytes);
    const bool same = crypto::equal(std::span(tag).first(bytes), want);
    CHECK_EQ(same, c["result"] == "valid");
    ++n;
  }
  return n;
}

template <class H>
std::size_t check_wycheproof_hkdf(const std::string& file) {
  std::size_t n = 0;
  for (const auto& c : read_vectors(file)) {
    if (!c.has("tcId"))
      continue;
    const auto prk = crypto::hkdf_extract<H>(hex(c["salt"]), hex(c["ikm"]));
    std::vector<std::byte> okm(std::stoul(c["size"]), std::byte{0xa5});
    const bool ok = crypto::hkdf_expand<H>(prk, hex(c["info"]), okm);
    if (c["result"] == "valid") {
      CHECK(ok);
      CHECK_EQ(to_hex(okm), c["okm"]);
    } else {
      // The only invalid cases ask for more than 255 hash lengths: refused, `out` intact.
      CHECK(!ok);
      CHECK(okm[0] == std::byte{0xa5} && okm.back() == std::byte{0xa5});
    }
    ++n;
  }
  return n;
}
} // namespace

TEST_CASE("crypto: hmac Wycheproof sets, including modified tags") {
  CHECK_EQ(check_wycheproof_hmac<crypto::sha256>("wycheproof_hmac_sha256.rsp"), 174u);
  CHECK_EQ(check_wycheproof_hmac<crypto::sha384>("wycheproof_hmac_sha384.rsp"), 174u);
  CHECK_EQ(check_wycheproof_hmac<crypto::sha512>("wycheproof_hmac_sha512.rsp"), 174u);
}

TEST_CASE("crypto: hkdf Wycheproof sets, including RFC 5869 and oversized output") {
  CHECK_EQ(check_wycheproof_hkdf<crypto::sha256>("wycheproof_hkdf_sha256.rsp"), 86u);
  CHECK_EQ(check_wycheproof_hkdf<crypto::sha384>("wycheproof_hkdf_sha384.rsp"), 83u);
  CHECK_EQ(check_wycheproof_hkdf<crypto::sha512>("wycheproof_hkdf_sha512.rsp"), 83u);
}

TEST_CASE("crypto: hmac keys longer than the block are hashed first") {
  // RFC 4231 test case 6: a 131-byte key.
  std::vector<std::byte> key(131, std::byte{0xaa});
  const std::string msg = "Test Using Larger Than Block-Size Key - Hash Key First";
  CHECK_EQ(to_hex(crypto::hmac<crypto::sha256>::mac(key, std::as_bytes(std::span(msg)))),
           "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}

TEST_CASE("crypto: hmac keys at the block-size boundary") {
  // Keys of 00 01 02 ...: a key of exactly the block is used as is; one byte more is
  // hashed. References from Python's hmac (OpenSSL), 2026-12-11.
  const std::string msg = "boundary";
  const auto m = std::as_bytes(std::span(msg));
  struct row {
    std::size_t n;
    const char *s256, *s384;
  };
  const row rows[] = {
      {64, "04660fc313657aa3500078e1f2788cc4e328654092b137f946516e4d7a17adae",
       "370261be79cb9997edb683669b4bcc0d4b964649025d42944af6b4b3777ffdbbb292c525a4eeb7ad04ecffbf2d0"
       "d7d50"},
      {65, "ea8a9678017bce7c50df43ced20cc4b112ed884969720bb2ec14e24ce582f037",
       "6443533eea57df6d15c91269cb02249cf1f4d0d9fda045feb1101bf2561edabd055cec812a142815af3861c4078"
       "d78cf"},
      {100, "d5a61b2cd0043569a61a883db6feb874deadc457083b773fc6145832126e42ba",
       "69c55ab5ae285d26a859dd26ad51c4750c3bd2f4c95e4c06e8aa703e7827f4c5c8a562ae5806cf0c734e90b1b57"
       "6fbde"},
      {128, "df4d7a4e015884a02055e6d7415fac7d2da10a8b6a608dc70bbf997f276b9033",
       "9056cf7bd13ae53f2821ff3f5d2c56b4d062c6c8a67eb9a27ad018cdf4316d744d0676e31381b31069af89c49ec"
       "5c1bb"},
      {129, "fcc4f1a2e8dd4f4128130b79d586296313be36e8e4bd6344c4e2127c28af5412",
       "28f964d9db01cfb793c3bf6eefffb25aa90e42112a3eb0543cb4543268243a4f7133a561ecf2c0d2adbf7469731"
       "5282b"},
  };
  for (const auto& r : rows) {
    std::vector<std::byte> key(r.n);
    for (std::size_t i = 0; i < r.n; ++i)
      key[i] = static_cast<std::byte>(i);
    CHECK_EQ(to_hex(crypto::hmac<crypto::sha256>::mac(key, m)), r.s256);
    CHECK_EQ(to_hex(crypto::hmac<crypto::sha384>::mac(key, m)), r.s384);
  }
}

TEST_CASE("crypto: hmac object continues and forks like the hash") {
  const std::string k = "key", a = "The quick brown fox ", b = "jumps over the lazy dog";
  crypto::hmac<crypto::sha256> m(std::as_bytes(std::span(k)));
  m.update(std::as_bytes(std::span(a)));
  const auto fork = m;
  m.update(std::as_bytes(std::span(b)));
  CHECK_EQ(to_hex(m.finish()), "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");
  CHECK(fork.finish() == crypto::hmac<crypto::sha256>::mac(std::as_bytes(std::span(k)),
                                                           std::as_bytes(std::span(a))));
}

TEST_CASE("crypto: equal compares every byte and the length") {
  std::byte a[33], b[33];
  for (int i = 0; i < 33; ++i)
    a[i] = b[i] = static_cast<std::byte>(i);
  CHECK(crypto::equal(a, b));
  for (int i = 0; i < 33; ++i)
    for (int bit = 0; bit < 8; ++bit) {
      b[i] ^= static_cast<std::byte>(1 << bit);
      CHECK(!crypto::equal(a, b));
      b[i] ^= static_cast<std::byte>(1 << bit);
    }
  CHECK(!crypto::equal(std::span(a).first(32), b));
  CHECK(crypto::equal(std::span(a).first(0), std::span(b).first(0)));
}

TEST_CASE("crypto: wipe zeroes the bytes") {
  // Every start in a word and every length up to four words, and nothing beside them.
  alignas(16) std::byte s[64];
  for (std::size_t from = 0; from < 9; ++from)
    for (std::size_t size = 0; size <= 33; ++size) {
      std::memset(s, 0x5a, sizeof s);
      crypto::wipe(std::span(s).subspan(from, size));
      for (std::size_t i = 0; i < sizeof s; ++i)
        CHECK(s[i] == (i >= from && i < from + size ? std::byte{0} : std::byte{0x5a}));
    }
}
