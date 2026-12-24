// ChaCha20, Poly1305 and the ChaCha20-Poly1305 AEAD (RFC 8439). Portable 32-bit code:
// ChaCha20 is additions, rotations and XORs; Poly1305 uses 26-bit limbs with 32x32->64
// multiplications, so the same code runs on the 32-bit targets. No branch or memory
// index depends on the key, the message or the tag.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/concepts.hpp>

namespace vtr::crypto {

// XORs `in` with the ChaCha20 key stream (RFC 8439 2.4) starting at block `counter` into
// `out` (same size; may be the same memory). The caller keeps counter + blocks under 2^32.
void chacha20_xor(std::span<const std::byte, 32> key, std::span<const std::byte, 12> nonce,
                  std::uint32_t counter, std::span<const std::byte> in,
                  std::span<std::byte> out) noexcept;

// The ChaCha20 block function (RFC 8439 2.3): 64 bytes of key stream.
void chacha20_block(std::span<const std::byte, 32> key, std::span<const std::byte, 12> nonce,
                    std::uint32_t counter, std::span<std::byte, 64> out) noexcept;

// Poly1305 (RFC 8439 2.5), incremental. The key is one-time: never reuse it.
class poly1305 {
public:
  static constexpr std::size_t tag_size = 16;
  explicit poly1305(std::span<const std::byte, 32> key) noexcept;
  poly1305(const poly1305&) = delete;
  poly1305& operator=(const poly1305&) = delete;
  ~poly1305() { wipe_object(*this); }

  void update(std::span<const std::byte> in) noexcept;
  // Pads the input so far with zeros to a multiple of 16 bytes (the AEAD's padding).
  void pad16() noexcept;
  [[nodiscard]] std::array<std::byte, 16> finish() noexcept;

private:
  void blocks(const std::byte* m, std::size_t n, std::uint32_t hibit) noexcept;
  std::uint32_t r_[5];
  std::uint32_t h_[5] = {};
  std::uint32_t pad_[4];
  std::byte buffer_[16]{};
  std::size_t used_ = 0;
};

// The AEAD (crypto::aead). A nonce must never repeat under one key: a repeat reveals that
// message's one-time Poly1305 key (so forgeries) and the XOR of the plaintexts. Nothing
// here tracks nonces; the caller derives them (see concepts.hpp).
class chacha20_poly1305 {
public:
  static constexpr std::size_t key_size = 32;
  static constexpr std::size_t nonce_size = 12;
  static constexpr std::size_t tag_size = 16;
  // The 32-bit block counter starts at 1: 2^32 - 1 blocks of 64 bytes (RFC 8439 2.8).
  static constexpr std::uint64_t max_message = (std::uint64_t{1} << 38) - 64;

  explicit chacha20_poly1305(std::span<const std::byte, 32> key) noexcept;
  chacha20_poly1305(const chacha20_poly1305&) noexcept = default;
  chacha20_poly1305& operator=(const chacha20_poly1305&) noexcept = default;
  ~chacha20_poly1305() { wipe(key_); }

  [[nodiscard]] bool seal(std::span<const std::byte, 12> nonce, std::span<const std::byte> aad,
                          std::span<const std::byte> plaintext,
                          std::span<std::byte> out) const noexcept;
  [[nodiscard]] bool open(std::span<const std::byte, 12> nonce, std::span<const std::byte> aad,
                          std::span<const std::byte> sealed,
                          std::span<std::byte> out) const noexcept;

private:
  friend class box; // opens to where `open` refuses to write
  // Whether `sealed`, at least a tag long, is a box of this key, nonce and aad.
  [[nodiscard]] bool genuine(std::span<const std::byte, 12> nonce, std::span<const std::byte> aad,
                             std::span<const std::byte> sealed) const noexcept;
  std::array<std::byte, 16> tag(std::span<const std::byte, 12> nonce,
                                std::span<const std::byte> aad,
                                std::span<const std::byte> ciphertext) const noexcept;
  std::byte key_[32];
};

static_assert(aead<chacha20_poly1305>);

} // namespace vtr::crypto
