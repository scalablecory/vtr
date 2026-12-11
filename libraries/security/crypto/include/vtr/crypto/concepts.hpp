// The contracts every algorithm of one kind meets (decision 0045). The TLS stack and the
// MAC and KDF templates are written against these, not against concrete types, so another
// provider's types (an OpenSSL adapter in tests, a hardware engine) can stand in.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::crypto {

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
//     nothing written, when the sizes disagree or the message exceeds max_message.
//   open(nonce, aad, sealed, out): out.size() == sealed.size() - tag_size. The tag is
//     checked, in constant time, before any plaintext is written: on false `out` is
//     untouched. `out` may begin at sealed.data().
template <class A>
concept aead = requires(const A a, std::span<const std::byte, 12> nonce,
                        std::span<const std::byte> in, std::span<std::byte> out) {
  { A::key_size } -> std::convertible_to<std::size_t>;
  { A::tag_size } -> std::convertible_to<std::size_t>;
  { A::max_message } -> std::convertible_to<std::uint64_t>;
  { a.seal(nonce, in, in, out) } -> std::same_as<bool>;
  { a.open(nonce, in, in, out) } -> std::same_as<bool>;
};

} // namespace vtr::crypto
