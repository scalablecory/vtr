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
