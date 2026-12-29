// Constant-time check (decision 0045): runs each secret-handling operation with its secret inputs
// marked undefined for valgrind's memcheck (VALGRIND_MAKE_MEM_UNDEFINED). A branch or a memory
// index that depends on a secret is then a "conditional jump depends on uninitialised value" or
// "use of uninitialised value" error, and ctest runs this under `valgrind --error-exitcode` so any
// such error fails the test. Outputs are marked defined again before they are compared (the
// comparison itself is public). Covered: the hashes, HMAC, HKDF, PBKDF2 (password), the AEADs, the
// HMAC-DRBG (its seed secret), X25519 and P-256/P-384 ECDH (private keys), ECDSA and Ed25519
// signing (private keys, nonces), key generation, keys as hexadecimal, the box (key, content),
// hmac::verify (secret, tag), Argon2id and the passphrase box (passphrase, pepper, content) but for
// the places in memory that it takes from its blocks. Public verdicts (a scalar in range, a nonzero
// r or s, a public key), and those places, pass through detail::declassify.
//
// `--planted` runs a deliberately leaky comparison instead; ctest expects that run to
// fail, which shows the check can fail. Without valgrind the client requests are no-ops
// and the binary only checks results.
#include <cstdio>
#include <cstring>
#include <valgrind/memcheck.h>
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/crypto/argon2.hpp>
#include <vtr/crypto/base64.hpp>
#include <vtr/crypto/blake2b.hpp>
#include <vtr/crypto/box.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/chacha20_poly1305.hpp>
#include <vtr/crypto/ecdh.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/hex.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/passphrase_box.hpp>
#include <vtr/crypto/pbkdf2.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/crypto/x25519.hpp>
#include <vtr/random/entropy.hpp>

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
  crypto::blake2b<> keyed{std::span(msg).first(40)};
  keyed.update(msg);
  auto d = keyed.finish();
  reveal(a);
  reveal(b);
  reveal(c);
  reveal(d);
  expect(a[0] != b[0] || b[0] != c[0] || a[1] != c[1] || d[0] != c[0], "hashes ran");
}

// A key from a passphrase: 600 KiB are segments of more than 128 blocks, with two lanes and two
// passes every kind of segment.
void argon2id() {
  static crypto::argon2_block memory[604];
  constexpr crypto::argon2_cost cost{.memory_kib = 600, .passes = 2, .lanes = 2};
  static_assert(cost.blocks() == 604);
  std::byte words[20], pepper[8], key[80];
  std::memset(words, 0x61, sizeof words);
  std::memset(pepper, 0x62, sizeof pepper);
  secret(words);
  secret(pepper);
  crypto::argon2id(key, std::span<const std::byte>(words), "saltsalt", cost, memory,
                   std::span<const std::byte>(pepper));
  reveal(key);
  expect(key[0] != key[1] || key[1] != key[2], "argon2id ran");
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
  std::byte stretched[33];
  crypto::pbkdf2<crypto::sha256>(stretched, key, "salt", 3);
  reveal(stretched);
  // Comparing two secret tags with equal() must not branch on them either.
  auto t_copy = t;
  const bool same = crypto::equal(t, t_copy);
  reveal(t);
  reveal(t2);
  reveal(okm);
  bool same_public = same;
  reveal(same_public);
  expect(ok && same_public && stretched[0] != stretched[1], "hmac, hkdf, pbkdf2, equal");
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
// the host has them, the accelerated instructions; key and plaintext secret. 300 bytes are
// more than two groups of blocks, single blocks and a part of one on every path.
void aes_gcm(crypto::cpu_features f) {
  std::byte key[32], nonce_bytes[12] = {}, msg[300], out[316], back[300];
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
  expect(ok && back[299] == std::byte{0x2c}, "aes-256-gcm round trip");
  ok = b.seal(nonce, msg, msg, out); // secret aad too
  reveal(out);
  expect(ok, "aes-128-gcm seal");
}

// An entropy source whose output memcheck treats as secret: everything the DRBG derives
// from it (keys, nonces) is then tracked.
struct secret_source {
  std::uint8_t next = 0x21;
  bool fill(std::span<std::byte> out) {
    for (auto& b : out)
      b = std::byte(next++);
    VALGRIND_MAKE_MEM_UNDEFINED(out.data(), out.size());
    return true;
  }
};

void drbg() {
  secret_source src;
  auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src)});
  bool ok = d.has_value();
  std::byte out[100];
  ok = ok && d->generate(out) && d->reseed() && d->generate(out, std::span(out, 10));
  reveal(out);
  expect(ok, "hmac_drbg instantiate, generate, reseed");
}

// X25519 with a secret private key: the ladder, the inversion, the all-zero check.
void x25519() {
  std::byte k[32], peer[32] = {std::byte{9}};
  std::memset(k, 0x77, sizeof k);
  secret(k);
  const auto me = crypto::x25519::from_private(std::span<const std::byte, 32>(k));
  auto s = me.agree(peer);
  bool ok = s.has_value();
  if (ok)
    reveal(*s);
  expect(ok, "x25519 agree");
  // Key generation through a secret DRBG.
  secret_source src;
  auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src)});
  expect(d.has_value() && crypto::x25519::generate(*d).has_value(), "x25519 generate");
}

// ECDH on both curves: secret private keys (from_private's range check and generate's
// rejection sampling declassify only their verdict), a public peer point.
template <class E>
void ecdh() {
  secret_source src;
  auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src)});
  auto peer = E::generate(*d);
  auto me = E::generate(*d);
  bool ok = peer.has_value() && me.has_value();
  if (ok) {
    auto pub = peer->public_key();
    reveal(pub);
    auto s = me->agree(pub);
    ok = s.has_value();
    if (ok)
      reveal(*s);
  }
  std::byte k[E::private_key_size];
  std::memset(k, 0x3c, sizeof k);
  secret(k);
  ok = ok && E::from_private(std::span<const std::byte, E::private_key_size>(k)).has_value();
  expect(ok, "ecdh generate, from_private, agree");
}

// ECDSA signing: the private key and the DRBG are secret; RFC 6979's nonce, k^-1 and s
// stay secret until the signature (public) is out.
template <class S>
void ecdsa() {
  secret_source src;
  auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src)});
  std::byte k[S::scalar_size], msg[40];
  std::memset(k, 0x42, sizeof k);
  std::memset(msg, 0x61, sizeof msg);
  secret(k);
  auto signer = S::signer::from_private(std::span<const std::byte, S::scalar_size>(k));
  bool ok = signer.has_value() && d.has_value();
  if (ok) {
    auto sig = signer->sign(*d, msg);
    ok = sig.has_value();
    if (ok) {
      reveal(*sig);
      auto pub = signer->public_key();
      reveal(pub);
      ok = S::verify(pub, msg, sig->view());
    }
  }
  expect(ok, "ecdsa sign");
  expect(d.has_value() && S::signer::generate(*d).has_value(), "ecdsa generate");
}

// Ed25519 signing with a secret seed and message.
void ed25519() {
  std::byte seed[32], msg[50];
  std::memset(seed, 0x19, sizeof seed);
  std::memset(msg, 0x2a, sizeof msg);
  secret(seed);
  secret(msg);
  const auto s = crypto::ed25519::signer::from_seed(std::span<const std::byte, 32>(seed));
  auto sig = s.sign(msg);
  reveal(sig);
  reveal(msg);
  auto pub = s.public_key();
  expect(crypto::ed25519::verify(pub, msg, sig), "ed25519 sign");
}

// A key drawn, written as hexadecimal, read back and kept: all of it secret.
template <class Key>
Key key_through_text() {
  secret_source src;
  const Key drawn = Key::generate(src);
  auto token = crypto::base64url(drawn.view());
  expect(token.characters.size() == (8 * Key::size_bytes + 5) / 6, "a key as base64url");
  auto text = crypto::hex(drawn.view());
  auto kept = crypto::from_hex<Key::size_bytes>(text);
  expect(kept.has_value(), "a key through hexadecimal");
  return Key::from_bytes(*kept);
}

// A box with a secret key and content; the nonce and the box are public, as is whether it
// opens.
void box() {
  secret_source src;
  const crypto::box b(key_through_text<crypto::box::key>(), src);
  std::byte msg[100], locked[128], back[100];
  std::memset(msg, 0x5a, sizeof msg);
  secret(msg);
  (void)b.lock(locked, {.name = "name", .content = msg});
  reveal(locked);
  const bool opened = b.open(back, "name", locked).has_value();
  locked[60] ^= std::byte{1};
  const bool refused = !b.open(back, "name", locked).has_value();
  bool same = crypto::equal(msg, back);
  reveal(same);
  expect(opened && refused && same, "box");
}

// A file under secret words: only whether it opens is public.
void passphrase() {
  secret_source src;
  std::byte words[16], msg[40];
  std::memset(words, 0x61, sizeof words);
  std::memset(msg, 0x5a, sizeof msg);
  secret(words);
  secret(msg);
  const auto text = std::span<const std::byte>(words);
  constexpr crypto::weak_cost cost{{.memory_kib = 16, .passes = 1}};
  auto file = crypto::passphrase_box::make(text, cost, src).lock({.name = "name", .content = msg});
  VALGRIND_MAKE_MEM_DEFINED(file.data(), file.size());
  const auto opens = [&] {
    return crypto::passphrase_box::open(text, "name", file, src).has_value();
  };
  const bool opened = opens();
  file[100] ^= std::byte{1}; // the content
  const bool damaged = !opens();
  file[40] ^= std::byte{1}; // the check
  const bool refused = !opens();
  expect(opened && damaged && refused, "passphrase box");
}

// The calls that take a kept key, or a source of chance in the place of the DRBG.
void keys_and_verify() {
  secret_source src;
  const crypto::ecdsa_p256_sha256::signer p256(key_through_text<crypto::ecdsa_p256_sha256::key>());
  const crypto::ecdsa_p384_sha384::signer p384(key_through_text<crypto::ecdsa_p384_sha384::key>());
  const crypto::ed25519::signer ed(key_through_text<crypto::ed25519::key>());
  auto a = p256.sign(src, "text");
  auto b = p384.sign(src, "text");
  auto c = ed.sign("text");
  reveal(a);
  reveal(b);
  reveal(c);
  auto a_key = p256.public_key();
  auto b_key = p384.public_key();
  auto c_key = ed.public_key();
  reveal(a_key);
  reveal(b_key);
  reveal(c_key);
  expect(crypto::ecdsa_p256_sha256::verify(a_key, "text", a.view()), "p256 key and source");
  expect(crypto::ecdsa_p384_sha384::verify(b_key, "text", b.view()), "p384 key and source");
  expect(crypto::ed25519::verify(c_key, "text", c), "ed25519 key");

  using mac = crypto::hmac<crypto::sha256>;
  std::byte key[32], tag[32];
  std::memset(key, 0x42, sizeof key);
  secret(key);
  std::memset(tag, 0x17, sizeof tag);
  expect(!mac::verify(key, "text", tag), "hmac verify refuses");
  expect(mac::verify(key, "text", mac::mac(key, "text")), "hmac verify");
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
    argon2id();
    macs_and_kdf();
    aead();
    aes_gcm({});
#if defined(__x86_64__)
    if (__builtin_cpu_supports("aes") && __builtin_cpu_supports("pclmul"))
      aes_gcm({.aes = true, .clmul = true});
#endif
    drbg();
    x25519();
    ecdh<crypto::ecdh_p256>();
    ecdh<crypto::ecdh_p384>();
    ecdsa<crypto::ecdsa_p256_sha256>();
    ecdsa<crypto::ecdsa_p384_sha384>();
    ed25519();
    box();
    passphrase();
    keys_and_verify();
  }
  const unsigned errors = VALGRIND_COUNT_ERRORS;
  std::printf("crypto ct: %s, %u memcheck errors, %d failures\n",
              RUNNING_ON_VALGRIND ? "under valgrind" : "not under valgrind (results only)", errors,
              failures);
  return failures == 0 && errors == 0 ? 0 : 1;
}
