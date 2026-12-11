// AES-GCM with the ARMv8 AES and PMULL instructions (FEAT_AES, FEAT_PMULL). Compiled
// with a target attribute, so a baseline build carries it; gcm_init selects it only when
// the caller's cpu_features report both. AESE does AddRoundKey, SubBytes and ShiftRows;
// AESMC does MixColumns. Round keys come from the shared key schedule.
#if defined(__aarch64__)

#include <arm_neon.h>
#include <cstring>
#include <vtr/crypto/detail/aes.hpp>

#if defined(__clang__)
#define VTR_ARMCE __attribute__((target("aes")))
#else
#define VTR_ARMCE __attribute__((target("+crypto")))
#endif

namespace vtr::crypto::detail {

namespace {

VTR_ARMCE inline uint8x16_t encrypt(const uint8x16_t* rk, int rounds, uint8x16_t s) noexcept {
  for (int r = 0; r < rounds - 1; ++r)
    s = vaesmcq_u8(vaeseq_u8(s, rk[r]));
  s = vaeseq_u8(s, rk[rounds - 1]);
  return veorq_u8(s, rk[rounds]);
}

VTR_ARMCE inline void load_keys(const gcm_key& k, uint8x16_t* rk) noexcept {
  for (int r = 0; r <= k.rounds; ++r)
    rk[r] = vld1q_u8(reinterpret_cast<const std::uint8_t*>(k.round_keys + 16 * r));
}

VTR_ARMCE inline uint8x16_t counter(const std::byte nonce[12], std::uint32_t ctr) noexcept {
  std::byte b[16];
  std::memcpy(b, nonce, 12);
  store_be32(b + 12, ctr);
  return vld1q_u8(reinterpret_cast<const std::uint8_t*>(b));
}

VTR_ARMCE inline u128 clmul64(std::uint64_t a, std::uint64_t b) noexcept {
  const poly128_t p = vmull_p64(static_cast<poly64_t>(a), static_cast<poly64_t>(b));
  const uint64x2_t v = vreinterpretq_u64_p128(p);
  return {vgetq_lane_u64(v, 1), vgetq_lane_u64(v, 0)};
}

} // namespace

VTR_ARMCE void arm_encrypt_block(const gcm_key& k, const std::byte in[16],
                                 std::byte out[16]) noexcept {
  uint8x16_t rk[15];
  load_keys(k, rk);
  const uint8x16_t s = encrypt(rk, k.rounds, vld1q_u8(reinterpret_cast<const std::uint8_t*>(in)));
  vst1q_u8(reinterpret_cast<std::uint8_t*>(out), s);
}

VTR_ARMCE void arm_ctr(const gcm_key& k, const std::byte nonce[12], std::uint32_t ctr,
                       const std::byte* in, std::byte* out, std::size_t n) noexcept {
  uint8x16_t rk[15];
  load_keys(k, rk);
  while (n >= 64) {
    uint8x16_t s[4];
    for (int b = 0; b < 4; ++b)
      s[b] = counter(nonce, ctr + static_cast<std::uint32_t>(b));
    for (int r = 0; r < k.rounds - 1; ++r)
      for (auto& x : s)
        x = vaesmcq_u8(vaeseq_u8(x, rk[r]));
    for (int b = 0; b < 4; ++b) {
      s[b] = veorq_u8(vaeseq_u8(s[b], rk[k.rounds - 1]), rk[k.rounds]);
      const uint8x16_t d = vld1q_u8(reinterpret_cast<const std::uint8_t*>(in + 16 * b));
      vst1q_u8(reinterpret_cast<std::uint8_t*>(out + 16 * b), veorq_u8(d, s[b]));
    }
    ctr += 4;
    in += 64;
    out += 64;
    n -= 64;
  }
  while (n != 0) {
    std::byte stream[16];
    vst1q_u8(reinterpret_cast<std::uint8_t*>(stream), encrypt(rk, k.rounds, counter(nonce, ctr)));
    const std::size_t take = n < 16 ? n : 16;
    for (std::size_t i = 0; i < take; ++i)
      out[i] = in[i] ^ stream[i];
    wipe(stream);
    ++ctr;
    in += take;
    out += take;
    n -= take;
  }
}

VTR_ARMCE void arm_ghash(const gcm_key& k, u128& y, const std::byte* in,
                         std::size_t blocks) noexcept {
  for (; blocks != 0; --blocks, in += 16) {
    y.hi ^= load_be64(in);
    y.lo ^= load_be64(in + 8);
    const u128 p0 = clmul64(y.lo, k.h_lo), p2 = clmul64(y.hi, k.h_hi);
    u128 p1 = clmul64(y.lo ^ y.hi, k.h_lo ^ k.h_hi);
    p1.hi ^= p0.hi ^ p2.hi;
    p1.lo ^= p0.lo ^ p2.lo;
    y = ghash_reduce(p2.hi, p2.lo ^ p1.hi, p0.hi ^ p1.lo, p0.lo);
  }
}

} // namespace vtr::crypto::detail

#endif
