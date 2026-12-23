// AES-GCM with the ARMv8 AES and PMULL instructions (FEAT_AES, FEAT_PMULL). Compiled
// with a target attribute, so a baseline build carries it; gcm_init selects it only when
// the caller's cpu_features report both. AESE does AddRoundKey, SubBytes and ShiftRows;
// AESMC does MixColumns. Round keys come from the shared key schedule and are read from
// the key, not copied: no copy of them is left on the stack.
//
// GHASH works on vectors holding a block as detail::u128 does: a big-endian 128-bit integer,
// its low half in lane 0. A sum of up to four products, each block with its own power of
// H, is reduced once. The same steps with PCLMULQDQ are in aes_x86.cpp: change both.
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

// Blocks from which arm_ghash makes the powers of H: below, they cost more than they save.
constexpr std::size_t powers_from = 8;
// The powers made: H to H^4.
constexpr std::size_t group_max = 4;

VTR_ARMCE inline uint8x16_t load(const std::byte* p) noexcept {
  return vld1q_u8(reinterpret_cast<const std::uint8_t*>(p));
}
VTR_ARMCE inline uint8x16_t round_key(const gcm_key& k, int r) noexcept {
  return load(k.round_keys + 16 * r);
}

VTR_ARMCE inline uint8x16_t encrypt(const gcm_key& k, uint8x16_t s) noexcept {
  for (int r = 0; r < k.rounds - 1; ++r)
    s = vaesmcq_u8(vaeseq_u8(s, round_key(k, r)));
  s = vaeseq_u8(s, round_key(k, k.rounds - 1));
  return veorq_u8(s, round_key(k, k.rounds));
}

VTR_ARMCE inline uint8x16_t counter(const std::byte nonce[12], std::uint32_t ctr) noexcept {
  std::byte b[16];
  std::memcpy(b, nonce, 12);
  store_be32(b + 12, ctr);
  return load(b);
}

// --- GHASH ---------------------------------------------------------------------------------

VTR_ARMCE inline uint64x2_t swap_halves(uint64x2_t v) noexcept { return vextq_u64(v, v, 1); }

VTR_ARMCE inline uint64x2_t load_block(const std::byte* p) noexcept {
  return swap_halves(vreinterpretq_u64_u8(vrev64q_u8(load(p))));
}

// The carry-less product of the two low halves, and of the two high ones.
VTR_ARMCE inline uint64x2_t multiply_low(uint64x2_t a, uint64x2_t b) noexcept {
  return vreinterpretq_u64_p128(vmull_p64(static_cast<poly64_t>(vgetq_lane_u64(a, 0)),
                                          static_cast<poly64_t>(vgetq_lane_u64(b, 0))));
}
VTR_ARMCE inline uint64x2_t multiply_high(uint64x2_t a, uint64x2_t b) noexcept {
  return vreinterpretq_u64_p128(vmull_high_p64(vreinterpretq_p64_u64(a), vreinterpretq_p64_u64(b)));
}

// h / x: h shifted left by one, and x^-1 = x^127 + x^6 + x + 1 added when a term fell out
// (by mask, not by branch; bit 127 - i of a value is the coefficient of x^i). A product
// with it needs no shift before its reduction.
VTR_ARMCE inline uint64x2_t times_x_inverse(uint64x2_t h) noexcept {
  const uint64x2_t inverse = {1, 0xc200000000000000};
  const uint64x2_t out =
      vreinterpretq_u64_s64(vdupq_laneq_s64(vshrq_n_s64(vreinterpretq_s64_u64(h), 63), 1));
  const uint64x2_t carry = vextq_u64(vdupq_n_u64(0), vshrq_n_u64(h, 63), 1);
  return veorq_u64(vorrq_u64(vshlq_n_u64(h, 1), carry), vandq_u64(out, inverse));
}

// A sum of 256-bit carry-less products, the middle terms (Karatsuba's) apart.
struct product {
  uint64x2_t lo, mid, hi;
};

VTR_ARMCE inline product multiply(uint64x2_t a, uint64x2_t b) noexcept {
  return {multiply_low(a, b),
          multiply_low(veorq_u64(a, swap_halves(a)), veorq_u64(b, swap_halves(b))),
          multiply_high(a, b)};
}

// The sum modulo x^128 + x^7 + x^2 + x + 1: the low 128 bits (the terms from x^128 up) are
// folded into the high ones, 64 bits at a time, x^128 being x^7 + x^2 + x + 1.
VTR_ARMCE inline uint64x2_t reduce(const product& p) noexcept {
  const uint64x2_t zero = vdupq_n_u64(0), polynomial = vdupq_n_u64(0xc200000000000000);
  const uint64x2_t mid = veorq_u64(p.mid, veorq_u64(p.lo, p.hi));
  uint64x2_t lo = veorq_u64(p.lo, vextq_u64(zero, mid, 1));
  const uint64x2_t hi = veorq_u64(p.hi, vextq_u64(mid, zero, 1));
  for (int i = 0; i < 2; ++i)
    lo = veorq_u64(swap_halves(lo), multiply_low(lo, polynomial));
  return veorq_u64(hi, lo);
}

} // namespace

VTR_ARMCE void arm_encrypt_block(const gcm_key& k, const std::byte in[16],
                                 std::byte out[16]) noexcept {
  vst1q_u8(reinterpret_cast<std::uint8_t*>(out), encrypt(k, load(in)));
}

VTR_ARMCE void arm_ctr(const gcm_key& k, const std::byte nonce[12], std::uint32_t ctr,
                       const std::byte* in, std::byte* out, std::size_t n) noexcept {
  while (n >= 64) {
    uint8x16_t s[4];
    for (int b = 0; b < 4; ++b)
      s[b] = counter(nonce, ctr + static_cast<std::uint32_t>(b));
    for (int r = 0; r < k.rounds - 1; ++r) {
      const uint8x16_t key = round_key(k, r);
      for (auto& x : s)
        x = vaesmcq_u8(vaeseq_u8(x, key));
    }
    const uint8x16_t before_last = round_key(k, k.rounds - 1), last = round_key(k, k.rounds);
    for (int b = 0; b < 4; ++b) {
      s[b] = veorq_u8(vaeseq_u8(s[b], before_last), last);
      vst1q_u8(reinterpret_cast<std::uint8_t*>(out + 16 * b), veorq_u8(load(in + 16 * b), s[b]));
    }
    ctr += 4;
    in += 64;
    out += 64;
    n -= 64;
  }
  while (n != 0) {
    std::byte stream[16];
    vst1q_u8(reinterpret_cast<std::uint8_t*>(stream), encrypt(k, counter(nonce, ctr)));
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
  const uint64x2_t zero = vdupq_n_u64(0);
  uint64x2_t power[group_max]; // power[i] is H^(i + 1) over x
  power[0] = times_x_inverse(uint64x2_t{k.h_lo, k.h_hi});
  uint64x2_t acc = {y.lo, y.hi};
  std::size_t group = 1; // blocks for each reduction
  if (blocks >= powers_from)
    for (; group < group_max; ++group)
      power[group] = reduce(multiply(power[group - 1], power[0]));
  while (blocks != 0) {
    // y = (y + x1) H^n + x2 H^(n-1) + ... + xn H, n being the group's size.
    std::size_t n = blocks < group ? blocks : group;
    blocks -= n;
    product sum = {zero, zero, zero};
    for (; n != 0; --n, in += 16) {
      const product p = multiply(veorq_u64(acc, load_block(in)), power[n - 1]);
      acc = zero;
      sum = {veorq_u64(sum.lo, p.lo), veorq_u64(sum.mid, p.mid), veorq_u64(sum.hi, p.hi)};
    }
    acc = reduce(sum);
  }
  for (volatile uint64x2_t& p : power) // key material
    p = zero;
  y = {vgetq_lane_u64(acc, 1), vgetq_lane_u64(acc, 0)};
}

} // namespace vtr::crypto::detail

#endif
