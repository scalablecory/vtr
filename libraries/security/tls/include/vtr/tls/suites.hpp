// The TLS 1.3 cipher suites (RFC 8446 B.4) as types, and static lists of them (decision
// 0045): a composition names the suites it offers as a suite_list, and only those
// suites' AEADs and hashes are compiled in. Dispatch on a negotiated code point is a fold
// over the list, not a table of function pointers.
//
// A suite type carries:
//   code          the cipher suite's code point
//   hash, aead    the crypto types (crypto::hash, crypto::aead)
//   max_records   the records one key may seal (RFC 8446 5.5): 2^24.5 full-size records
//                 for AES-GCM (rounded down); for ChaCha20-Poly1305 the sequence number
//                 wraps first, so the 64-bit limit applies
//   make(key, f)  the keyed AEAD, from a key and the CPU features (AES-GCM picks its
//                 implementation from them; ChaCha20-Poly1305 ignores them)
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/crypto/chacha20_poly1305.hpp>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/crypto/sha2.hpp>

namespace vtr::tls {

// The 64-bit sequence number's own limit: sequence numbers 0 to 2^64 - 2 are used, so
// the counter never has to wrap (RFC 8446 5.3 requires a rekey or close before it would).
inline constexpr std::uint64_t sequence_limit = std::numeric_limits<std::uint64_t>::max();

// floor(2^24.5): RFC 8446 5.5's AES-GCM limit per key.
inline constexpr std::uint64_t aes_gcm_max_records = 23'726'566;

struct aes_128_gcm_sha256 {
  static constexpr std::uint16_t code = 0x1301;
  using hash = crypto::sha256;
  using aead = crypto::aes128_gcm;
  static constexpr std::uint64_t max_records = aes_gcm_max_records;
  static aead make(std::span<const std::byte, aead::key_size> key,
                   crypto::cpu_features f) noexcept {
    return aead(key, f);
  }
};

struct aes_256_gcm_sha384 {
  static constexpr std::uint16_t code = 0x1302;
  using hash = crypto::sha384;
  using aead = crypto::aes256_gcm;
  static constexpr std::uint64_t max_records = aes_gcm_max_records;
  static aead make(std::span<const std::byte, aead::key_size> key,
                   crypto::cpu_features f) noexcept {
    return aead(key, f);
  }
};

struct chacha20_poly1305_sha256 {
  static constexpr std::uint16_t code = 0x1303;
  using hash = crypto::sha256;
  using aead = crypto::chacha20_poly1305;
  static constexpr std::uint64_t max_records = sequence_limit;
  static aead make(std::span<const std::byte, aead::key_size> key, crypto::cpu_features) noexcept {
    return aead(key);
  }
};

template <class S>
concept cipher_suite =
    crypto::hash<typename S::hash> && crypto::aead<typename S::aead> && requires {
      { S::code } -> std::convertible_to<std::uint16_t>;
      { S::max_records } -> std::convertible_to<std::uint64_t>;
    } && S::aead::tag_size == 16;

// The suites a composition offers, in its order of preference.
template <cipher_suite... S>
struct suite_list {
  static_assert(sizeof...(S) > 0, "a suite list names at least one suite");
  static constexpr std::size_t size = sizeof...(S);
  static constexpr std::uint16_t codes[sizeof...(S)] = {S::code...};
  // The largest digest of the suites' hashes (the size of a traffic secret).
  static constexpr std::size_t max_digest = std::max({S::hash::digest_size...});
  template <template <class...> class F>
  using apply = F<S...>;

  [[nodiscard]] static constexpr bool contains(std::uint16_t code) noexcept {
    return ((S::code == code) || ...);
  }

  // Calls f(S{}) for the suite with this code point; false when the list has none.
  template <class F>
  static bool visit(std::uint16_t code, F&& f) {
    return ((S::code == code ? (f(S{}), true) : false) || ...);
  }
};

using default_suites = suite_list<aes_128_gcm_sha256, aes_256_gcm_sha384, chacha20_poly1305_sha256>;

} // namespace vtr::tls
