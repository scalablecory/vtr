// AES-128-GCM and AES-256-GCM (FIPS 197, NIST SP 800-38D) with 96-bit nonces and 128-bit
// tags, the AEADs of TLS 1.3's two AES suites.
//
// The implementation is chosen once, when the key is set, from the cpu_features the
// caller passes (decision 0045): AES-NI with PCLMULQDQ on x86-64, the ARMv8 AES and PMULL
// instructions on AArch64, or portable code everywhere. The portable AES is bitsliced
// (the S-box is GF(2^8) inversion computed with logic operations, no tables) and the
// portable GHASH multiplies with integer multiplications on spaced bits, so neither
// indexes memory or branches on the key or the data. The key schedule is the same
// constant-time code on every path.
//
// When the build's target guarantees the instructions (`__AES__`, `__PCLMUL__` and
// `__SSSE3__` on x86-64, as `-maes -mpclmul -mssse3` or a -march that has them;
// `__ARM_FEATURE_AES` on AArch64), the portable cipher and GHASH are not compiled and the
// key has no bitsliced round keys (decision 0045, pay for use): every key takes the
// accelerated path, whatever cpu_features says. VTR_CRYPTO_AES_GUARANTEED is 1 then.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/cpu_features.hpp>

#if (defined(__x86_64__) && defined(__AES__) && defined(__PCLMUL__) && defined(__SSSE3__)) ||      \
    (defined(__aarch64__) && defined(__ARM_FEATURE_AES))
#define VTR_CRYPTO_AES_GUARANTEED 1
#else
#define VTR_CRYPTO_AES_GUARANTEED 0
#endif

namespace vtr::crypto {

namespace detail {

enum class gcm_impl : std::uint8_t { portable, x86, arm };

// The keyed state shared by both key sizes; the functions are in src/aes_gcm.cpp.
struct gcm_key {
  std::uint8_t rounds = 0; // 10 or 14
  gcm_impl impl = gcm_impl::portable;
  alignas(16) std::byte round_keys[15 * 16];
  std::uint64_t h_hi = 0, h_lo = 0; // the hash key H = E(K, 0), as two big-endian halves
#if !VTR_CRYPTO_AES_GUARANTEED
  // The portable path's round keys, bitsliced across 4 blocks (8 planes per round key).
  std::uint64_t sliced[15][8];
#endif
};

void gcm_init(gcm_key& k, std::span<const std::byte> key, cpu_features f) noexcept;
[[nodiscard]] bool gcm_seal(const gcm_key& k, std::span<const std::byte, 12> nonce,
                            std::span<const std::byte> aad, std::span<const std::byte> plaintext,
                            std::span<std::byte> out) noexcept;
[[nodiscard]] bool gcm_open(const gcm_key& k, std::span<const std::byte, 12> nonce,
                            std::span<const std::byte> aad, std::span<const std::byte> sealed,
                            std::span<std::byte> out) noexcept;

// The block cipher alone, for tests: encrypts one 16-byte block.
void aes_encrypt_block(const gcm_key& k, const std::byte in[16], std::byte out[16]) noexcept;

} // namespace detail

// The AEAD (crypto::aead). A nonce must never repeat under one key: a repeat reveals the
// GHASH key H, which allows forging any message under that key, and the XOR of the
// plaintexts. Nothing here tracks nonces; the caller derives them (see concepts.hpp).
template <std::size_t KeyBytes>
class aes_gcm {
  static_assert(KeyBytes == 16 || KeyBytes == 32, "AES-128 or AES-256");

public:
  static constexpr std::size_t key_size = KeyBytes;
  static constexpr std::size_t nonce_size = 12;
  static constexpr std::size_t tag_size = 16;
  // SP 800-38D 5.2.1.1: at most 2^39 - 256 bits of plaintext (2^32 - 2 blocks).
  static constexpr std::uint64_t max_message = ((std::uint64_t{1} << 32) - 2) * 16;

  explicit aes_gcm(std::span<const std::byte, KeyBytes> key, cpu_features f = {}) noexcept {
    detail::gcm_init(k_, key, f);
  }
  aes_gcm(const aes_gcm&) noexcept = default;
  aes_gcm& operator=(const aes_gcm&) noexcept = default;
  ~aes_gcm() { wipe_object(k_); }

  [[nodiscard]] bool seal(std::span<const std::byte, 12> nonce, std::span<const std::byte> aad,
                          std::span<const std::byte> plaintext,
                          std::span<std::byte> out) const noexcept {
    return detail::gcm_seal(k_, nonce, aad, plaintext, out);
  }
  [[nodiscard]] bool open(std::span<const std::byte, 12> nonce, std::span<const std::byte> aad,
                          std::span<const std::byte> sealed,
                          std::span<std::byte> out) const noexcept {
    return detail::gcm_open(k_, nonce, aad, sealed, out);
  }

  // Which implementation the key selected (for tests and diagnostics).
  [[nodiscard]] detail::gcm_impl implementation() const noexcept { return k_.impl; }
  [[nodiscard]] const detail::gcm_key& keyed() const noexcept { return k_; }

private:
  detail::gcm_key k_;
};

using aes128_gcm = aes_gcm<16>;
using aes256_gcm = aes_gcm<32>;
static_assert(aead<aes128_gcm>);
static_assert(aead<aes256_gcm>);

} // namespace vtr::crypto
