// Shared between the portable AES-GCM code and the accelerated paths (aes_x86.cpp,
// aes_arm.cpp), which are compiled with target attributes so a baseline build carries
// them and the key's cpu_features choose among them at run time.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/crypto/aes_gcm.hpp>

namespace vtr::crypto::detail {

// The GHASH state Y and key H are 128-bit integers holding the blocks big-endian (the
// first byte's most significant bit is bit 127): two 64-bit halves.
struct u128 {
  std::uint64_t hi, lo;
};

// Reduces a 256-bit carry-less product of two such values (x3 most significant) to
// the GHASH product: shift left by one (the bit-reflected representation), then reduce
// modulo x^128 + x^7 + x^2 + x + 1 (Gueron and Kounavis, "Intel Carry-Less
// Multiplication Instruction and its Usage for Computing the GCM Mode", algorithm 5).
inline u128 ghash_reduce(std::uint64_t x3, std::uint64_t x2, std::uint64_t x1,
                         std::uint64_t x0) noexcept {
  x3 = (x3 << 1) | (x2 >> 63);
  x2 = (x2 << 1) | (x1 >> 63);
  x1 = (x1 << 1) | (x0 >> 63);
  x0 <<= 1;
  const std::uint64_t d = x1 ^ (x0 << 63) ^ (x0 << 62) ^ (x0 << 57);
  const std::uint64_t e1 = d >> 1, e0 = (x0 >> 1) | (d << 63);
  const std::uint64_t f1 = d >> 2, f0 = (x0 >> 2) | (d << 62);
  const std::uint64_t g1 = d >> 7, g0 = (x0 >> 7) | (d << 57);
  return {x3 ^ d ^ e1 ^ f1 ^ g1, x2 ^ x0 ^ e0 ^ f0 ^ g0};
}

#if defined(__x86_64__)
void x86_encrypt_block(const gcm_key& k, const std::byte in[16], std::byte out[16]) noexcept;
// XORs n bytes of `in` with the key stream of counter blocks nonce || ctr, ctr + 1, ...
void x86_ctr(const gcm_key& k, const std::byte nonce[12], std::uint32_t ctr, const std::byte* in,
             std::byte* out, std::size_t n) noexcept;
// Absorbs `blocks` 16-byte blocks into y.
void x86_ghash(const gcm_key& k, u128& y, const std::byte* in, std::size_t blocks) noexcept;
#endif

#if defined(__aarch64__)
void arm_encrypt_block(const gcm_key& k, const std::byte in[16], std::byte out[16]) noexcept;
void arm_ctr(const gcm_key& k, const std::byte nonce[12], std::uint32_t ctr, const std::byte* in,
             std::byte* out, std::size_t n) noexcept;
void arm_ghash(const gcm_key& k, u128& y, const std::byte* in, std::size_t blocks) noexcept;
#endif

} // namespace vtr::crypto::detail
