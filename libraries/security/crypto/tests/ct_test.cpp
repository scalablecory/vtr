// Constant-time check (decision 0045): runs each secret-handling operation with its secret
// inputs marked undefined for valgrind's memcheck (VALGRIND_MAKE_MEM_UNDEFINED). A branch
// or a memory index that depends on a secret is then a "conditional jump depends on
// uninitialised value" or "use of uninitialised value" error, and ctest runs this under
// `valgrind --error-exitcode` so any such error fails the test. Outputs are marked defined
// again before they are compared (the comparison itself is public).
//
// `--planted` runs a deliberately leaky comparison instead; ctest expects that run to
// fail, which shows the check can fail. Without valgrind the client requests are no-ops
// and the binary only checks results.
#include <cstdio>
#include <cstring>
#include <valgrind/memcheck.h>
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/chacha20_poly1305.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>

using namespace vtr;

namespace {

template <class T>
void secret(T& t) {
  VALGRIND_MAKE_MEM_UNDEFINED(&t, sizeof t);
}
template <class T>
void reveal(T& t) {
  VALGRIND_MAKE_MEM_DEFINED(&t, sizeof t);
}

int failures = 0;
void expect(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAILED: %s\n", what);
    ++failures;
  }
}

void hashes() {
  std::byte msg[200];
  for (int i = 0; i < 200; ++i)
    msg[i] = std::byte(i);
  secret(msg);
  auto a = crypto::sha256::hash(msg);
  auto b = crypto::sha384::hash(msg);
  auto c = crypto::sha512::hash(msg);
  reveal(a);
  reveal(b);
  reveal(c);
  expect(a[0] != b[0] || b[0] != c[0] || a[1] != c[1], "hashes ran");
}

void macs_and_kdf() {
  std::byte key[100], msg[77];
  std::memset(key, 0x42, sizeof key);
  std::memset(msg, 0x17, sizeof msg);
  secret(key);
  auto t = crypto::hmac<crypto::sha256>::mac(std::span(key).first(32), msg);
  auto t2 = crypto::hmac<crypto::sha384>::mac(key, msg); // a long key: hashed first
  auto prk = crypto::hkdf_extract<crypto::sha256>({}, key);
  std::byte okm[80];
  const bool ok = crypto::hkdf_expand<crypto::sha256>(prk, msg, okm);
  // Comparing two secret tags with equal() must not branch on them either.
  auto t_copy = t;
  const bool same = crypto::equal(t, t_copy);
  reveal(t);
  reveal(t2);
  reveal(okm);
  bool same_public = same;
  reveal(same_public);
  expect(ok && same_public, "hmac, hkdf, equal");
}

void aead() {
  std::byte key[32], nonce_bytes[12] = {}, msg[100], out[116], back[100];
  std::memset(key, 0x33, sizeof key);
  std::memset(msg, 0x5a, sizeof msg);
  secret(key);
  secret(msg);
  const crypto::chacha20_poly1305 a{std::span<const std::byte, 32>(key)};
  const std::span<const std::byte, 12> nonce(nonce_bytes);
  const bool sealed = a.seal(nonce, {}, msg, out);
  // The ciphertext and tag are public once sealed: they go on the wire.
  reveal(out);
  const bool opened = a.open(nonce, {}, out, back);
  reveal(back);
  expect(sealed && opened && back[99] == std::byte{0x5a}, "chacha20-poly1305 round trip");
  // A forged tag: open() must reject it without branching on the secret computed tag
  // (only on the public result of the constant-time comparison).
  out[100] ^= std::byte{1};
  expect(!a.open(nonce, {}, out, back), "forged tag refused");
}

// AES-GCM on the portable path (the bitsliced cipher and the spaced-bit GHASH) and, when
// the host has them, the accelerated instructions; key and plaintext secret.
void aes_gcm(crypto::cpu_features f) {
  std::byte key[32], nonce_bytes[12] = {}, msg[100], out[116], back[100];
  std::memset(key, 0x6b, sizeof key);
  std::memset(msg, 0x2c, sizeof msg);
  secret(key);
  secret(msg);
  const crypto::aes256_gcm a{std::span<const std::byte, 32>(key), f};
  const crypto::aes128_gcm b{std::span<const std::byte, 16>(key, 16), f};
  const std::span<const std::byte, 12> nonce(nonce_bytes);
  bool ok = a.seal(nonce, {}, msg, out);
  reveal(out);
  ok = ok && a.open(nonce, {}, out, back);
  reveal(back);
  expect(ok && back[99] == std::byte{0x2c}, "aes-256-gcm round trip");
  ok = b.seal(nonce, msg, msg, out); // secret aad too
  reveal(out);
  expect(ok, "aes-128-gcm seal");
}

// The controls, which the check must catch in every build: a table load indexed by a
// secret (a cache-timing leak) and a branch on a secret whose arm has a side effect.
// (An early-exit comparison is not a reliable control: clang -O2 turns it into a
// branchless vector compare, which is constant time.)
volatile std::byte table[256];
volatile int side_effect = 0;
void planted() {
  std::byte a[16];
  std::memset(a, 1, sizeof a);
  secret(a);
  const std::byte loaded = table[static_cast<unsigned>(a[0])]; // secret index
  (void)loaded;
  if (a[1] == std::byte{1}) // secret branch
    side_effect = side_effect + 1;
  expect(true, "planted");
}

} // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "--planted") == 0) {
    planted();
  } else {
    hashes();
    macs_and_kdf();
    aead();
    aes_gcm({});
#if defined(__x86_64__)
    if (__builtin_cpu_supports("aes") && __builtin_cpu_supports("pclmul"))
      aes_gcm({.aes = true, .clmul = true});
#endif
  }
  const unsigned errors = VALGRIND_COUNT_ERRORS;
  std::printf("crypto ct: %s, %u memcheck errors, %d failures\n",
              RUNNING_ON_VALGRIND ? "under valgrind" : "not under valgrind (results only)", errors,
              failures);
  return failures == 0 && errors == 0 ? 0 : 1;
}
