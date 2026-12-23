// AES-GCM with AES-NI and PCLMULQDQ (x86-64). Compiled with target attributes, so a
// baseline build carries it; gcm_init selects it only when the caller's cpu_features
// report both instruction sets. Round keys come from the shared key schedule (AES-NI
// uses the FIPS 197 byte order as is) and are read from the key, not copied: no copy of
// them is left on the stack.
//
// GHASH works on vectors holding a block as detail::u128 does: a big-endian 128-bit integer.
// A sum of up to four products, each block with its own power of H, is reduced once
// (Gueron and Kounavis, "Intel Carry-Less Multiplication Instruction and its Usage for
// Computing the GCM Mode"). The same steps with NEON are in aes_arm.cpp: change both.
#if defined(__x86_64__)

#include <cstring>
#include <immintrin.h>
#include <vtr/crypto/detail/aes.hpp>

#define VTR_AESNI __attribute__((target("aes,pclmul,ssse3")))

namespace vtr::crypto::detail {

namespace {

// Blocks ciphered side by side: an AES round takes 4 to 7 cycles and one or two start in
// each, so their rounds overlap in the pipeline.
constexpr int cipher_width = 4;
// Blocks from which x86_ghash makes the powers of H: below, they cost more than they save.
constexpr std::size_t powers_from = 8;
// The powers made: H to H^4.
constexpr std::size_t group_max = 4;

VTR_AESNI inline __m128i load(const void* p) noexcept {
  return _mm_loadu_si128(static_cast<const __m128i*>(p));
}
VTR_AESNI inline void store(void* p, __m128i v) noexcept {
  _mm_storeu_si128(static_cast<__m128i*>(p), v);
}

// Zeroes secret vectors through a volatile pointer, as wipe() does octets.
VTR_AESNI inline void wipe_vectors(__m128i* v, int count) noexcept {
  volatile __m128i* p = v;
  for (int i = 0; i < count; ++i)
    p[i] = _mm_setzero_si128();
}

VTR_AESNI inline __m128i byte_swap(__m128i v) noexcept {
  return _mm_shuffle_epi8(v, _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15));
}

VTR_AESNI inline __m128i swap_halves(__m128i v) noexcept { return _mm_shuffle_epi32(v, 0x4e); }

// The key stream of `cipher_width` counter blocks. `ctr` is the first as a big-endian integer, so
// its counter is the low 32-bit lane; round keys are aligned (gcm_key).
VTR_AESNI inline void key_stream(const gcm_key& k, __m128i ctr,
                                 __m128i (&out)[cipher_width]) noexcept {
  const auto* rk = reinterpret_cast<const __m128i*>(k.round_keys);
  __m128i s[cipher_width];
  for (int b = 0; b < cipher_width; ++b)
    s[b] = _mm_xor_si128(byte_swap(_mm_add_epi32(ctr, _mm_set_epi32(0, 0, 0, b))), rk[0]);
  for (int r = 1; r < k.rounds; ++r)
    for (auto& x : s)
      x = _mm_aesenc_si128(x, rk[r]);
  for (int b = 0; b < cipher_width; ++b)
    out[b] = _mm_aesenclast_si128(s[b], rk[k.rounds]);
}

// --- GHASH ---------------------------------------------------------------------------------

// The reduction polynomial's low terms, 1 + x + x^2 + x^7 without the 1, in the high half
// (bit 127 - i of a value is the coefficient of x^i); the low half's 1 is x^127, which
// times_x_inverse needs.
VTR_AESNI inline __m128i polynomial() noexcept {
  return _mm_set_epi64x(static_cast<long long>(0xc200000000000000), 1);
}

// h / x: h shifted left by one, and x^-1 = x^127 + x^6 + x + 1 added when a term fell out
// (by mask, not by branch). A product with it needs no shift before its reduction.
VTR_AESNI inline __m128i times_x_inverse(__m128i h) noexcept {
  const __m128i out = _mm_shuffle_epi32(_mm_srai_epi32(h, 31), 0xff);
  const __m128i carry = _mm_slli_si128(_mm_srli_epi64(h, 63), 8);
  return _mm_xor_si128(_mm_or_si128(_mm_slli_epi64(h, 1), carry), _mm_and_si128(out, polynomial()));
}

// A sum of 256-bit carry-less products, the middle terms (Karatsuba's) apart.
struct product {
  __m128i lo, mid, hi;
};

VTR_AESNI inline product multiply(__m128i a, __m128i b) noexcept {
  return {_mm_clmulepi64_si128(a, b, 0x00),
          _mm_clmulepi64_si128(_mm_xor_si128(a, swap_halves(a)), _mm_xor_si128(b, swap_halves(b)),
                               0x00),
          _mm_clmulepi64_si128(a, b, 0x11)};
}

// The sum modulo x^128 + x^7 + x^2 + x + 1: the low 128 bits (the terms from x^128 up) are
// folded into the high ones, 64 bits at a time, x^128 being x^7 + x^2 + x + 1.
VTR_AESNI inline __m128i reduce(const product& p) noexcept {
  const __m128i mid = _mm_xor_si128(p.mid, _mm_xor_si128(p.lo, p.hi));
  __m128i lo = _mm_xor_si128(p.lo, _mm_slli_si128(mid, 8));
  const __m128i hi = _mm_xor_si128(p.hi, _mm_srli_si128(mid, 8));
  for (int i = 0; i < 2; ++i)
    lo = _mm_xor_si128(swap_halves(lo), _mm_clmulepi64_si128(lo, polynomial(), 0x10));
  return _mm_xor_si128(hi, lo);
}

} // namespace

VTR_AESNI void x86_encrypt_block(const gcm_key& k, const std::byte in[16],
                                 std::byte out[16]) noexcept {
  const auto* rk = reinterpret_cast<const __m128i*>(k.round_keys);
  __m128i s = _mm_xor_si128(load(in), rk[0]);
  for (int r = 1; r < k.rounds; ++r)
    s = _mm_aesenc_si128(s, rk[r]);
  store(out, _mm_aesenclast_si128(s, rk[k.rounds]));
}

VTR_AESNI void x86_ctr(const gcm_key& k, const std::byte nonce[12], std::uint32_t ctr,
                       const std::byte* in, std::byte* out, std::size_t n) noexcept {
  std::byte first[16];
  std::memcpy(first, nonce, 12);
  store_be32(first + 12, ctr);
  __m128i c = byte_swap(load(first));
  const __m128i step = _mm_set_epi32(0, 0, 0, cipher_width);
  __m128i s[cipher_width];
  while (n != 0) {
    key_stream(k, c, s);
    c = _mm_add_epi32(c, step);
    int b = 0;
    for (; b < cipher_width && n >= 16; ++b, n -= 16, in += 16, out += 16)
      store(out, _mm_xor_si128(load(in), s[b]));
    if (b == cipher_width)
      continue;
    // The last octets, fewer than a block, through a block of their own.
    __m128i last = _mm_setzero_si128();
    std::memcpy(&last, in, n);
    last = _mm_xor_si128(last, s[b]);
    std::memcpy(out, &last, n);
    wipe_vectors(&last, 1);
    break;
  }
  wipe_vectors(s, cipher_width);
}

VTR_AESNI void x86_ghash(const gcm_key& k, u128& y, const std::byte* in,
                         std::size_t blocks) noexcept {
  __m128i power[group_max]; // power[i] is H^(i + 1) over x
  power[0] = times_x_inverse(
      _mm_set_epi64x(static_cast<long long>(k.h_hi), static_cast<long long>(k.h_lo)));
  __m128i acc = _mm_set_epi64x(static_cast<long long>(y.hi), static_cast<long long>(y.lo));
  std::size_t group = 1; // blocks for each reduction
  if (blocks >= powers_from)
    for (; group < group_max; ++group)
      power[group] = reduce(multiply(power[group - 1], power[0]));
  while (blocks != 0) {
    // y = (y + x1) H^n + x2 H^(n-1) + ... + xn H, n being the group's size.
    std::size_t n = blocks < group ? blocks : group;
    blocks -= n;
    product sum = {_mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_si128()};
    for (; n != 0; --n, in += 16) {
      const product p = multiply(_mm_xor_si128(acc, byte_swap(load(in))), power[n - 1]);
      acc = _mm_setzero_si128();
      sum = {_mm_xor_si128(sum.lo, p.lo), _mm_xor_si128(sum.mid, p.mid),
             _mm_xor_si128(sum.hi, p.hi)};
    }
    acc = reduce(sum);
  }
  wipe_vectors(power, group_max);
  alignas(16) std::uint64_t out[2];
  store(out, acc);
  y = {out[1], out[0]};
}

} // namespace vtr::crypto::detail

#endif
