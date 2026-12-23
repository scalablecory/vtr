// AES and AES-GCM against NIST's CAVP files (ECB known answers, GCM encrypt and decrypt
// with forged tags), the Wycheproof AES-GCM set and SP 800-38D's reference GHASH, run on
// every implementation the host has: the portable one always, AES-NI with PCLMULQDQ on
// x86-64, the ARMv8 AES and PMULL instructions on AArch64 (qemu-user's -cpu max has them).
#include "vectors.hpp"
#include <cstring>
#include <random>
#include <vector>
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/testing/testing.hpp>
#if defined(__aarch64__)
#include <sys/auxv.h>
#endif
#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#include <ucontext.h>
#define VTR_TEST_OWN_STACK 1
#endif
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) ||                         \
    __has_feature(memory_sanitizer)
#undef VTR_TEST_OWN_STACK // the sanitizers keep locals elsewhere
#endif
#endif

using namespace vtr;
using namespace vtr::crypto::testing;
using crypto::detail::gcm_impl;

namespace {

// The accelerated features this host has (the test may probe; the library may not).
crypto::cpu_features host() {
#if defined(__x86_64__)
  return {.aes = __builtin_cpu_supports("aes") && __builtin_cpu_supports("pclmul"),
          .clmul = __builtin_cpu_supports("pclmul") && __builtin_cpu_supports("ssse3")};
#elif defined(__aarch64__)
  const unsigned long hw = getauxval(AT_HWCAP);
  return {.aes = (hw & (1ul << 3)) != 0, .clmul = (hw & (1ul << 4)) != 0}; // HWCAP_AES, PMULL
#else
  return {};
#endif
}

// The feature sets to run: portable, and the host's acceleration when it has one. A
// build whose target guarantees the instructions has no portable path: one set.
std::vector<crypto::cpu_features> variants() {
  std::vector<crypto::cpu_features> v{crypto::cpu_features{}};
  if (!VTR_CRYPTO_AES_GUARANTEED && host().aes && host().clmul)
    v.push_back(host());
  return v;
}

const char* name(gcm_impl i) {
  return i == gcm_impl::x86 ? "x86" : i == gcm_impl::arm ? "arm" : "portable";
}

template <std::size_t N>
std::span<const std::byte, N> fixed(const std::vector<std::byte>& v) {
  return std::span<const std::byte, N>(v.data(), N);
}

// One block through the cipher, for the ECB known answers.
std::string encrypt_block(const std::vector<std::byte>& key, const std::vector<std::byte>& pt,
                          crypto::cpu_features f) {
  std::byte out[16];
  if (key.size() == 16) {
    const crypto::aes128_gcm a(fixed<16>(key), f);
    crypto::detail::aes_encrypt_block(a.keyed(), pt.data(), out);
  } else {
    const crypto::aes256_gcm a(fixed<32>(key), f);
    crypto::detail::aes_encrypt_block(a.keyed(), pt.data(), out);
  }
  return to_hex(out);
}

std::size_t check_ecb(const std::string& file, crypto::cpu_features f) {
  std::size_t n = 0;
  for (const auto& c : read_vectors(file)) {
    if (!c.has("CIPHERTEXT") || !c.group.count("ENCRYPT"))
      continue;
    CHECK_EQ(encrypt_block(hex(c["KEY"]), hex(c["PLAINTEXT"]), f), c["CIPHERTEXT"]);
    ++n;
  }
  return n;
}

// seal and open through the right key size; `ok` false means open refused.
struct gcm_result {
  bool ok;
  std::vector<std::byte> out;
};
gcm_result gcm_seal(const std::vector<std::byte>& key, const std::vector<std::byte>& iv,
                    const std::vector<std::byte>& aad, const std::vector<std::byte>& pt,
                    crypto::cpu_features f) {
  std::vector<std::byte> out(pt.size() + 16);
  bool ok;
  if (key.size() == 16)
    ok = crypto::aes128_gcm(fixed<16>(key), f).seal(fixed<12>(iv), aad, pt, out);
  else
    ok = crypto::aes256_gcm(fixed<32>(key), f).seal(fixed<12>(iv), aad, pt, out);
  return {ok, out};
}
gcm_result gcm_open(const std::vector<std::byte>& key, const std::vector<std::byte>& iv,
                    const std::vector<std::byte>& aad, const std::vector<std::byte>& sealed,
                    crypto::cpu_features f) {
  std::vector<std::byte> out(sealed.size() - 16, std::byte{0xa5});
  bool ok;
  if (key.size() == 16)
    ok = crypto::aes128_gcm(fixed<16>(key), f).open(fixed<12>(iv), aad, sealed, out);
  else
    ok = crypto::aes256_gcm(fixed<32>(key), f).open(fixed<12>(iv), aad, sealed, out);
  return {ok, out};
}

bool untouched(const std::vector<std::byte>& v) {
  for (auto b : v)
    if (b != std::byte{0xa5})
      return false;
  return true;
}

// SP 800-38D algorithm 1 (bit by bit), the reference the fast GHASHes are checked with.
std::vector<std::byte> ref_gf_mul(std::vector<std::byte> x, const std::vector<std::byte>& y) {
  std::vector<std::byte> z(16), v = y;
  for (int i = 0; i < 128; ++i) {
    if ((static_cast<unsigned>(x[i / 8]) >> (7 - i % 8)) & 1)
      for (int j = 0; j < 16; ++j)
        z[j] ^= v[j];
    const bool lsb = (static_cast<unsigned>(v[15]) & 1) != 0;
    for (int j = 15; j > 0; --j)
      v[j] = static_cast<std::byte>((static_cast<unsigned>(v[j]) >> 1) |
                                    ((static_cast<unsigned>(v[j - 1]) & 1) << 7));
    v[0] = static_cast<std::byte>(static_cast<unsigned>(v[0]) >> 1);
    if (lsb)
      v[0] ^= std::byte{0xe1};
  }
  return z;
}

} // namespace

TEST_CASE("crypto: aes FIPS 197 appendix C examples") {
  for (auto f : variants()) {
    std::vector<std::byte> key(32), pt(16);
    for (int i = 0; i < 32; ++i)
      key[i] = static_cast<std::byte>(i);
    for (int i = 0; i < 16; ++i)
      pt[i] = static_cast<std::byte>(i * 0x11);
    CHECK_EQ(encrypt_block(std::vector<std::byte>(key.begin(), key.begin() + 16), pt, f),
             "69c4e0d86a7b0430d8cdb78070b4c55a");
    CHECK_EQ(encrypt_block(key, pt, f), "8ea2b7ca516745bfeafc49904b496089");
  }
}

TEST_CASE("crypto: aes CAVP ECB known answers, 128- and 256-bit keys") {
  for (auto f : variants()) {
    std::size_t n = 0;
    for (const char* t : {"GFSbox", "KeySbox", "VarKey", "VarTxt"})
      for (const char* k : {"128", "256"})
        n += check_ecb(std::string("ECB") + t + k + ".rsp", f);
    // GFSbox 7 + 5, KeySbox 21 + 16, VarKey 128 + 256, VarTxt 128 + 128.
    CHECK_EQ(n, 689u);
  }
}

TEST_CASE("crypto: aes-gcm CAVP encryption, 96-bit IVs and 128-bit tags") {
  for (auto f : variants()) {
    std::size_t n = 0;
    for (const char* file : {"gcmEncryptExtIV128.rsp", "gcmEncryptExtIV256.rsp"})
      for (const auto& c : read_vectors(file)) {
        if (!c.has("Tag"))
          continue;
        const auto r = gcm_seal(hex(c["Key"]), hex(c["IV"]), hex(c["AAD"]), hex(c["PT"]), f);
        REQUIRE(r.ok);
        CHECK_EQ(to_hex(r.out), c["CT"] + c["Tag"]);
        ++n;
      }
    CHECK_EQ(n, 750u);
  }
}

TEST_CASE("crypto: aes-gcm CAVP decryption, including forged tags") {
  for (auto f : variants()) {
    std::size_t n = 0, forged = 0;
    for (const char* file : {"gcmDecrypt128.rsp", "gcmDecrypt256.rsp"})
      for (const auto& c : read_vectors(file)) {
        if (!c.has("Tag"))
          continue;
        auto sealed = hex(c["CT"]);
        const auto tag = hex(c["Tag"]);
        sealed.insert(sealed.end(), tag.begin(), tag.end());
        const auto r = gcm_open(hex(c["Key"]), hex(c["IV"]), hex(c["AAD"]), sealed, f);
        if (c.has("FAIL")) {
          CHECK(!r.ok);
          CHECK(untouched(r.out));
          ++forged;
        } else {
          CHECK(r.ok);
          CHECK_EQ(to_hex(r.out), c["PT"]);
        }
        ++n;
      }
    CHECK_EQ(n, 750u);
    CHECK(forged > 300);
  }
}

TEST_CASE("crypto: aes-gcm Wycheproof set for 128- and 256-bit keys") {
  for (auto f : variants()) {
    std::size_t n = 0, skipped = 0;
    for (const auto& c : read_vectors("wycheproof_aes_gcm.rsp")) {
      if (!c.has("tcId"))
        continue;
      const auto key = hex(c["key"]), iv = hex(c["iv"]);
      if ((key.size() != 16 && key.size() != 32) || iv.size() != 12 || c["tagSize"] != "128") {
        ++skipped; // AES-192, other nonce or tag sizes: not expressible through the types
        continue;
      }
      auto sealed = hex(c["ct"]);
      const auto tag = hex(c["tag"]);
      sealed.insert(sealed.end(), tag.begin(), tag.end());
      const auto r = gcm_open(key, iv, hex(c["aad"]), sealed, f);
      const bool valid = c["result"] == "valid";
      CHECK_EQ(r.ok, valid);
      if (valid) {
        CHECK_EQ(to_hex(r.out), c["msg"]);
        const auto s = gcm_seal(key, iv, hex(c["aad"]), hex(c["msg"]), f);
        CHECK(s.out == sealed);
      } else {
        CHECK(untouched(r.out));
      }
      ++n;
    }
    CHECK_EQ(n, 133u); // 54 of them invalid
    CHECK_EQ(n + skipped, 316u);
  }
}

// Review P10C-8: with the instructions guaranteed by the target, the portable code and
// the bitsliced round keys are not compiled, and every key is accelerated
// (crypto_aes_gcm_guaranteed_test is this file built with -maes -mpclmul -mssse3).
TEST_CASE("crypto: aes-gcm on a target that guarantees the instructions has no portable path") {
  std::vector<std::byte> key(16);
#if VTR_CRYPTO_AES_GUARANTEED
  static_assert(sizeof(crypto::detail::gcm_key) <= 16 + 15 * 16 + 16);
  CHECK(crypto::aes128_gcm(fixed<16>(key)).implementation() != gcm_impl::portable);
  std::printf("guaranteed: %s\n", name(crypto::aes128_gcm(fixed<16>(key)).implementation()));
#else
  static_assert(sizeof(crypto::detail::gcm_key) >= 15 * 8 * 8);
  CHECK(crypto::aes128_gcm(fixed<16>(key)).implementation() == gcm_impl::portable);
#endif
}

// The choice between paths, and their agreement: only where there is a portable path.
#if !VTR_CRYPTO_AES_GUARANTEED
TEST_CASE("crypto: aes-gcm selects the accelerated path only when both features exist") {
  std::vector<std::byte> key(16);
  CHECK(crypto::aes128_gcm(fixed<16>(key)).implementation() == gcm_impl::portable);
  CHECK(crypto::aes128_gcm(fixed<16>(key), {.aes = true, .clmul = false}).implementation() ==
        gcm_impl::portable);
  CHECK(crypto::aes128_gcm(fixed<16>(key), {.aes = false, .clmul = true}).implementation() ==
        gcm_impl::portable);
  if (host().aes && host().clmul) {
    const auto impl = crypto::aes128_gcm(fixed<16>(key), host()).implementation();
    CHECK(impl != gcm_impl::portable);
    std::printf("accelerated path: %s\n", name(impl));
  } else {
    std::printf("no accelerated path on this host\n");
  }
}

TEST_CASE("crypto: aes-gcm implementations agree on random keys, lengths and aad") {
  const auto vs = variants();
  if (vs.size() < 2)
    SKIP("this host has no accelerated AES-GCM to compare against");
  std::mt19937_64 rng(38);
  auto bytes = [&](std::size_t n) {
    std::vector<std::byte> v(n);
    for (auto& b : v)
      b = static_cast<std::byte>(rng());
    return v;
  };
  for (int i = 0; i < 300; ++i) {
    const auto key = bytes(i % 2 ? 32 : 16), iv = bytes(12), aad = bytes(rng() % 70),
               pt = bytes(rng() % 300);
    const auto a = gcm_seal(key, iv, aad, pt, vs[0]);
    const auto b = gcm_seal(key, iv, aad, pt, vs[1]);
    CHECK(a.out == b.out);
  }
}
#endif

TEST_CASE("crypto: ghash matches SP 800-38D's bitwise algorithm") {
  // With an empty message and a one-block aad X, the tag is X H^2 + L H + E(K, J0) (L
  // the lengths block). Two such tags under one key and nonce differ by (X + X') H^2:
  // that difference is checked against the reference multiplication for random X, X'.
  std::mt19937_64 rng(1);
  for (auto f : variants()) {
    for (int i = 0; i < 64; ++i) {
      std::vector<std::byte> key(16), iv(12), x(16), x2(16);
      for (auto* v : {&key, &iv, &x, &x2})
        for (auto& b : *v)
          b = static_cast<std::byte>(rng());
      const auto t1 = gcm_seal(key, iv, x, {}, f).out, t2 = gcm_seal(key, iv, x2, {}, f).out;
      // H = E(K, 0).
      std::vector<std::byte> zero(16), h(16);
      const crypto::aes128_gcm a(fixed<16>(key), f);
      crypto::detail::aes_encrypt_block(a.keyed(), zero.data(), h.data());
      std::vector<std::byte> d(16);
      for (int j = 0; j < 16; ++j)
        d[j] = x[j] ^ x2[j];
      const auto want = ref_gf_mul(ref_gf_mul(d, h), h);
      std::vector<std::byte> got(16);
      for (int j = 0; j < 16; ++j)
        got[j] = t1[j] ^ t2[j];
      CHECK(got == want);
    }
  }
}

TEST_CASE("crypto: aes-gcm long message matches pyca/cryptography") {
  // 1000 bytes run the four-block loops; the CAVP messages are all shorter than 64.
  // Reference: AESGCM(key).encrypt(iv, pt, aad) hashed with SHA-256, computed with the
  // Python cryptography package (OpenSSL).
  for (auto f : variants())
    for (std::size_t n : {16u, 32u}) {
      std::vector<std::byte> key(n), iv(12), aad(20), pt(1000);
      for (std::size_t i = 0; i < n; ++i)
        key[i] = static_cast<std::byte>(i * 13 + 1);
      for (std::size_t i = 0; i < 12; ++i)
        iv[i] = static_cast<std::byte>(i);
      for (std::size_t i = 0; i < 20; ++i)
        aad[i] = static_cast<std::byte>(i);
      for (std::size_t i = 0; i < 1000; ++i)
        pt[i] = static_cast<std::byte>(i * 7);
      const auto r = gcm_seal(key, iv, aad, pt, f);
      REQUIRE(r.ok);
      CHECK_EQ(to_hex(crypto::sha256::hash(r.out)),
               n == 16 ? "4e48c9b3f73cda7f2d983786cbaab3d630a3315d5543c64a2925fe800498d868"
                       : "e5bc5341478f377d69ea20a7d01c199346c3cebbb7e970582952db7b935f651d");
    }
}

TEST_CASE("crypto: aes-gcm seals and opens in place and refuses wrong sizes") {
  for (auto f : variants()) {
    std::vector<std::byte> key(32, std::byte{3}), iv(12, std::byte{4}), aad(9, std::byte{5});
    const crypto::aes256_gcm a(fixed<32>(key), f);
    for (std::size_t len : {0u, 1u, 15u, 16u, 17u, 63u, 64u, 65u, 1000u}) {
      std::vector<std::byte> msg(len);
      for (std::size_t i = 0; i < len; ++i)
        msg[i] = static_cast<std::byte>(i * 7);
      std::vector<std::byte> copy(len + 16), buf(msg);
      buf.resize(len + 16);
      REQUIRE(a.seal(fixed<12>(iv), aad, msg, copy));
      REQUIRE(a.seal(fixed<12>(iv), aad, std::span(buf).first(len), buf));
      CHECK(buf == copy);
      REQUIRE(a.open(fixed<12>(iv), aad, buf, std::span(buf).first(len)));
      CHECK(std::equal(msg.begin(), msg.end(), buf.begin()));
      // Any flipped bit of the record is refused, with nothing written.
      std::vector<std::byte> out(len, std::byte{0xa5});
      for (std::size_t i = 0; i < copy.size(); i += 5) {
        copy[i] ^= std::byte{0x80};
        CHECK(!a.open(fixed<12>(iv), aad, copy, out));
        copy[i] ^= std::byte{0x80};
      }
      CHECK(untouched(out));
    }
    std::vector<std::byte> msg(10), out(25), big(27), small(15);
    CHECK(!a.seal(fixed<12>(iv), aad, msg, out));
    CHECK(!a.seal(fixed<12>(iv), aad, msg, big));
    CHECK(!a.open(fixed<12>(iv), aad, small, std::span(out).first(0)));
  }
}

namespace {

std::vector<std::byte> pattern(std::size_t n, unsigned start) {
  std::vector<std::byte> v(n);
  for (std::size_t i = 0; i < n; ++i)
    v[i] = static_cast<std::byte>(i * 7 + start);
  return v;
}

} // namespace

// Text and additional data of every length from 0 to 300 cross each edge of the accelerated paths:
// a part of a block, single blocks, groups of 4, the switch to them at 8, and the remainders.
TEST_CASE("crypto: aes-gcm at every length to 300, apart and in place, matches the reference") {
  const auto vs = variants();
  for (std::size_t bits : {128u, 256u}) {
    const auto key = pattern(bits / 8, 1);
    for (auto f : vs) {
      crypto::sha256 all;
      for (std::size_t n = 0; n <= 300; ++n) {
        const auto iv = pattern(12, static_cast<unsigned>(n)), text = pattern(n, 3),
                   aad = pattern(300 - n, 5);
        const auto sealed = gcm_seal(key, iv, aad, text, f);
        REQUIRE(sealed.ok);
        all.update(sealed.out);
        CHECK(sealed.out == gcm_seal(key, iv, aad, text, vs[0]).out);
        const auto opened = gcm_open(key, iv, aad, sealed.out, f);
        CHECK(opened.ok && opened.out == text);

        auto buf = text; // in place, both ways
        buf.resize(n + 16);
        auto in_place = [&](const auto& a) {
          CHECK(a.seal(fixed<12>(iv), aad, std::span(buf).first(n), buf));
          CHECK(buf == sealed.out);
          CHECK(a.open(fixed<12>(iv), aad, buf, std::span(buf).first(n)));
          CHECK(std::equal(text.begin(), text.end(), buf.begin()));
        };
        if (bits == 128)
          in_place(crypto::aes128_gcm(fixed<16>(key), f));
        else
          in_place(crypto::aes256_gcm(fixed<32>(key), f));

        const auto only_aad =
            gcm_seal(key, pattern(12, static_cast<unsigned>(n + 1)), pattern(n, 9), {}, f);
        REQUIRE(only_aad.ok);
        all.update(only_aad.out);
      }
      // SHA-256 of pyca/cryptography's AESGCM outputs for the same inputs, in this order.
      CHECK_EQ(to_hex(all.finish()),
               bits == 128 ? "46706a4f4bd0678e2202f7d9eaf414a0cb0bdb01ae36a67e6aa06e07c20f2556"
                           : "595b3044c9eb08a7614662e3d8d9c2b159f7308cd5ba3ac7ee24aec9688c8020");
    }
  }
}

#if defined(VTR_TEST_OWN_STACK)
namespace {

// Runs `work` on a stack of its own, which outlives it to be searched.
class own_stack {
public:
  template <class F>
  void run(F& work) {
    ucontext_t inside;
    getcontext(&inside);
    inside.uc_stack.ss_sp = memory_.data();
    inside.uc_stack.ss_size = memory_.size();
    inside.uc_link = &outside_;
    current = [](void* w) { (*static_cast<F*>(w))(); };
    argument = &work;
    makecontext(&inside, [] { current(argument); }, 0);
    swapcontext(&outside_, &inside);
  }
  [[nodiscard]] bool holds(std::span<const std::byte> secret) const {
    return std::search(memory_.begin(), memory_.end(), secret.begin(), secret.end()) !=
           memory_.end();
  }

private:
  static inline void (*current)(void*) = nullptr;
  static inline void* argument = nullptr;
  ucontext_t outside_{};
  std::vector<std::byte> memory_ = std::vector<std::byte>(256 * 1024);
};

} // namespace

// Evidence, not a guarantee: whether a register is spilled is the compiler's choice, so the
// search speaks for the builds that run it. Those are GCC 14 at -Og (linux-gcc) and Clang 20
// at -O2 (linux-clang; linux-aarch64 for the Arm path), and only for a 300-octet message with
// a 128-bit key. No other level, compiler or sanitizer build is covered.
TEST_CASE("crypto: aes-gcm's instructions leave no key stream, round key or power of H behind") {
  if (!host().aes || !host().clmul)
    SKIP("this host has no accelerated AES-GCM");
  const auto key = pattern(16, 1), iv = pattern(12, 2), text = pattern(300, 3);
  const crypto::aes128_gcm a(fixed<16>(key), host());
  std::vector<std::byte> sealed(316), opened(300);
  bool ok_seal = false, ok_open = false;
  auto seal = [&] { ok_seal = a.seal(fixed<12>(iv), {}, text, sealed); };
  auto open = [&] { ok_open = a.open(fixed<12>(iv), {}, sealed, opened); };
  // A stack for each: the one's work would cover what the other leaves.
  own_stack sealing, opening;
  sealing.run(seal);
  opening.run(open);
  REQUIRE(ok_seal);
  REQUIRE(ok_open);
  REQUIRE(opened == text);
  auto left_behind = [&](std::span<const std::byte> secret) {
    return sealing.holds(secret) || opening.holds(secret);
  };

  for (std::size_t at = 0; at + 16 <= text.size(); at += 16) {
    std::vector<std::byte> stream(16);
    for (std::size_t i = 0; i < 16; ++i)
      stream[i] = sealed[at + i] ^ text[at + i];
    CHECK(!left_behind(stream));
  }
  for (int r = 0; r <= a.keyed().rounds; ++r)
    CHECK(!left_behind(std::span(a.keyed().round_keys).subspan(16 * r, 16)));
  // The paths hold H^i over x, x^-1 being x^127 + x^6 + x + 1, the last octet first.
  std::vector<std::byte> zero(16), h(16), inverse(16);
  crypto::detail::aes_encrypt_block(a.keyed(), zero.data(), h.data());
  inverse[0] = std::byte{0xc2};
  inverse[15] = std::byte{0x01};
  auto power = ref_gf_mul(h, inverse);
  std::string left; // the exponents found
  for (int i = 1; i <= 4; ++i) {
    if (left_behind(std::vector<std::byte>(power.rbegin(), power.rend())))
      left += " " + std::to_string(i);
    power = ref_gf_mul(power, h);
  }
  CHECK_EQ(left, "");
}
#endif
