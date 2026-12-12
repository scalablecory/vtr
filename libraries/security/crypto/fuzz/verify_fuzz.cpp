// Fuzzes the public-key code that takes untrusted input: the signature verifiers (ECDSA
// DER and P1363 on P-256 and P-384, Ed25519, RSA PKCS#1 v1.5 and PSS), the point and key
// decoders (SEC 1 points through ECDH, X25519 peers, Ed25519 keys, RSA moduli and
// exponents). Under fixed keys a random signature must not verify (a forgery traps);
// under keys taken from the input anything may happen except a crash. Messages signed by
// the library must verify (round trips), and DER signatures must decode to what was
// encoded. The first byte picks the mode.
#include <array>
#include <cstdint>
#include <cstring>
#include <vtr/crypto/detail/ec.hpp>
#include <vtr/crypto/ecdh.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/rsa.hpp>
#include <vtr/crypto/x25519.hpp>
#include <vtr/random/entropy.hpp>

namespace {

using namespace vtr;
using namespace vtr::crypto;

// A 2048-bit RSA modulus (Wycheproof rsa_signature_2048_sha256, the first group's key).
constexpr char rsa_modulus_hex[] =
    "a2b451a07d0aa5f96e455671513550514a8a5b462ebef717094fa1fee82224e637f9746d3f7cafd31878d8"
    "0325b6ef5a1700f65903b469429e89d6eac8845097b5ab393189db92512ed8a7711a1253facd20f79c15e8"
    "247f3d3e42e46e48c98e254a2fe9765313a03eff8f17e1a029397a1fa26a8dce26f490ed81299615d9814c"
    "22da610428e09c7d9658594266f5c021d0fceca08d945a12be82de4d1ece6b4c03145b5d3495d4ed5411eb"
    "878daf05fd7afc3e09ada0f1126422f590975a1969816f48698bcbba1b4d9cae79d460d8f9f85e7975005d"
    "9bc22c4e5ac0f7c1a45d12569a62807d3b9a02e5a530e773066f453d1f5b4c2e9cf7820283f742b9d5";
static_assert(sizeof rsa_modulus_hex == 513);

struct keys {
  random::seeded_source src{1};
  hmac_drbg drbg;
  ecdsa_p256_sha256::signer p256;
  ecdsa_p384_sha384::signer p384;
  ed25519::signer ed;
  ecdh_p256 dh256;
  ecdh_p384 dh384;
  x25519 x;
  std::array<std::byte, 256> rsa_n{};
  keys()
      : drbg(std::move(*hmac_drbg::instantiate({.entropy = random::entropy_ref(src)}))),
        p256(std::move(*ecdsa_p256_sha256::signer::generate(drbg))),
        p384(std::move(*ecdsa_p384_sha384::signer::generate(drbg))),
        ed(std::move(*ed25519::signer::generate(drbg))),
        dh256(std::move(*ecdh_p256::generate(drbg))), dh384(std::move(*ecdh_p384::generate(drbg))),
        x(std::move(*x25519::generate(drbg))) {
    for (std::size_t i = 0; i < rsa_n.size(); ++i) {
      auto nib = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
      rsa_n[i] = static_cast<std::byte>(nib(rsa_modulus_hex[2 * i]) * 16 +
                                        nib(rsa_modulus_hex[2 * i + 1]));
    }
  }
};

keys& fixed() {
  static keys k;
  return k;
}

constexpr std::byte e65537[3] = {std::byte{1}, std::byte{0}, std::byte{1}};
constexpr std::byte e3[1] = {std::byte{3}};

void trap_if(bool b) {
  if (b)
    __builtin_trap();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0 || size > 2048)
    return 0;
  keys& k = fixed();
  const auto in = std::as_bytes(std::span(data, size)).subspan(1);
  // A split of the body: the second byte (if any) says how long the first part is.
  const std::size_t cut = in.empty() ? 0 : std::size_t(data[1]) % (in.size() + 1);
  const auto first = in.first(cut), rest = in.subspan(cut);
  switch (data[0] % 8) {
  case 0: { // ECDSA P-256 DER under a fixed key; and a round trip of the body
    trap_if(ecdsa_p256_sha256::verify(k.p256.public_key(), rest, first));
    trap_if(ecdsa_p256_sha256::verify_digest(k.p256.public_key(), rest, first));
    const auto sig = k.p256.sign(k.drbg, in);
    trap_if(!sig || !ecdsa_p256_sha256::verify(k.p256.public_key(), in, sig->view()));
    std::byte raw[64];
    trap_if(!detail::der_decode<detail::weierstrass<detail::p256_params>>(raw, sig->view()));
    break;
  }
  case 1: // ECDSA P-384, DER and P1363, under a fixed key
    trap_if(ecdsa_p384_sha384::verify(k.p384.public_key(), rest, first));
    trap_if(ecdsa_p384_sha384::verify_raw(k.p384.public_key(), rest, first));
    break;
  case 2: { // ECDSA with the key from the input (point decoding), P1363 and DER
    (void)ecdsa_p256_sha256::verify_raw(first, rest, rest);
    (void)ecdsa_p384_sha384::verify(first, rest, rest);
    break;
  }
  case 3: { // Ed25519 under a fixed key; and a round trip
    trap_if(ed25519::verify(k.ed.public_key(), rest, first));
    const auto sig = k.ed.sign(in);
    trap_if(!ed25519::verify(k.ed.public_key(), in, sig));
    break;
  }
  case 4: // Ed25519 with the key from the input
    (void)ed25519::verify(first, rest, rest);
    break;
  case 5: { // key exchange with the peer's share from the input
    const auto a = k.dh256.agree(in);
    const auto b = k.dh384.agree(in);
    const auto c = k.x.agree(in);
    // Only the right sizes can succeed.
    trap_if(a && in.size() != 65);
    trap_if(b && in.size() != 97);
    trap_if(c && in.size() != 32);
    break;
  }
  case 6: { // RSA under a fixed key: the body as the signature, padded to the modulus
    std::array<std::byte, 256> sig{};
    std::memcpy(sig.data(), first.data(), first.size() < 256 ? first.size() : 256);
    const rsa_public_key key{k.rsa_n, e65537};
    trap_if(rsa_pkcs1_sha256::verify(key, rest, sig));
    trap_if(rsa_pss_sha256::verify(key, rest, sig));
    trap_if(rsa_pkcs1_sha512::verify(key, rest, sig));
    break;
  }
  default: { // RSA with the modulus from the input
    const rsa_public_key key{first, (data[0] & 8) != 0 ? std::span<const std::byte>(e3) : e65537};
    (void)rsa_pkcs1_sha384::verify(
        key, rest, rest.first(rest.size() < first.size() ? rest.size() : first.size()));
    (void)rsa_pss_sha384::verify(key, rest, first);
    break;
  }
  }
  return 0;
}
