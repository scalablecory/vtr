// The contracts every algorithm of one kind meets (decision 0045). The TLS stack and the
// MAC and KDF templates are written against these, not against concrete types, so another
// provider's types (an OpenSSL adapter in tests, a hardware engine) can stand in.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/crypto/error.hpp>
#include <vtr/crypto/secret.hpp>

namespace vtr::crypto {

class hmac_drbg;

// An incremental hash. `finish` is const: it pads a copy of the state, so a running hash
// (the TLS transcript) can be read at any point and continued. Copying forks the hash.
template <class H>
concept hash = std::copyable<H> && std::default_initializable<H> &&
               requires(H h, const H ch, std::span<const std::byte> in) {
                 { H::block_size } -> std::convertible_to<std::size_t>;
                 { H::digest_size } -> std::convertible_to<std::size_t>;
                 h.update(in);
                 { ch.finish() } -> std::same_as<std::array<std::byte, H::digest_size>>;
               };

template <hash H>
using digest_of = std::array<std::byte, H::digest_size>;

// An authenticated cipher with a 96-bit nonce and a 128-bit tag, keyed at construction.
//   seal(nonce, aad, plaintext, out): out.size() == plaintext.size() + tag_size; the
//     ciphertext then the tag. `out` may begin at plaintext.data() (in place). False, with
//     nothing written, when the sizes disagree, the message exceeds max_message, or `out`
//     overlaps the plaintext at another offset, the aad or the nonce.
//   open(nonce, aad, sealed, out): out.size() == sealed.size() - tag_size. The tag is
//     checked, in constant time, before any plaintext is written: on false `out` is
//     untouched. `out` may begin at sealed.data(); at another offset inside it: false.
// A nonce must never be used twice under one key (review P10C-9). The types are stateless
// and copyable, so nothing here can prevent it; the caller derives nonces so they cannot
// repeat (TLS 1.3: the record sequence number XORed into the per-key IV, RFC 8446 5.3).
// A repeat under AES-GCM reveals the GHASH key and allows forgeries under that key; under
// ChaCha20-Poly1305 it reveals that message's one-time Poly1305 key; under both, the XOR of
// the two plaintexts.
template <class A>
concept aead = requires(const A a, std::span<const std::byte, 12> nonce,
                        std::span<const std::byte> in, std::span<std::byte> out) {
  { A::key_size } -> std::convertible_to<std::size_t>;
  { A::tag_size } -> std::convertible_to<std::size_t>;
  { A::max_message } -> std::convertible_to<std::uint64_t>;
  { a.seal(nonce, in, in, out) } -> std::same_as<bool>;
  { a.open(nonce, in, in, out) } -> std::same_as<bool>;
};

// An ephemeral key-exchange share (X25519, ECDH on P-256 and P-384). The type is the key
// share: `generate` draws a private key from the DRBG and fails only when the DRBG cannot
// reseed (error::entropy_failure); `public_key()` is the encoding sent to the peer
// (RFC 8446 4.2.8.2); `agree` validates the peer's encoding and refuses an invalid point,
// the all-zero X25519 output and infinity (error::invalid_public_key,
// error::zero_shared_secret). The private key and the shared secret are wiped secrets.
template <class K>
concept key_exchange = requires(const K k, hmac_drbg& drbg, std::span<const std::byte> peer) {
  { K::public_key_size } -> std::convertible_to<std::size_t>;
  { K::shared_secret_size } -> std::convertible_to<std::size_t>;
  { K::generate(drbg) } -> std::same_as<std::expected<K, error>>;
  { k.public_key() } -> std::convertible_to<std::span<const std::byte>>;
  { k.agree(peer) } -> std::same_as<std::expected<secret<K::shared_secret_size>, error>>;
};

// A signature scheme's verification (one TLS SignatureScheme or X.509 algorithm): true
// only for a valid signature by `public_key` over `message`. Every input is untrusted:
// malformed keys and signatures are false, never undefined behaviour.
template <class V>
concept verifier = requires(const typename V::public_key& key, std::span<const std::byte> m) {
  { V::verify(key, m, m) } -> std::same_as<bool>;
};

// A signature scheme's signing key. `sign` may draw from the DRBG (ECDSA's hedged nonce;
// Ed25519 is deterministic and draws nothing) and fails only when the DRBG does.
template <class S>
concept signer = requires(const S s, hmac_drbg& drbg, std::span<const std::byte> m) {
  { s.public_key() } -> std::convertible_to<std::span<const std::byte>>;
  { s.sign(drbg, m) } -> std::same_as<std::expected<typename S::signature, error>>;
};

} // namespace vtr::crypto
