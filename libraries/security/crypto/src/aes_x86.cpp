// AES-GCM with AES-NI and PCLMULQDQ (x86-64). Compiled with target attributes, so a
// baseline build carries it; gcm_init selects it only when the caller's cpu_features
// report both instruction sets. Round keys come from the shared key schedule (AES-NI
// uses the FIPS 197 byte order as is); the GHASH reduction is the shared one.
#if defined(__x86_64__)

#include <cstring>
#include <immintrin.h>
#include <vtr/crypto/detail/aes.hpp>

#define VTR_AESNI __attribute__((target("aes,pclmul,ssse3")))

namespace vtr::crypto::detail {

namespace {

VTR_AESNI inline __m128i encrypt(const __m128i* rk, int rounds, __m128i s) noexcept {
  s = _mm_xor_si128(s, rk[0]);
  for (int r = 1; r < rounds; ++r)
    s = _mm_aesenc_si128(s, rk[r]);
  return _mm_aesenclast_si128(s, rk[rounds]);
}

VTR_AESNI inline void load_keys(const gcm_key& k, __m128i* rk) noexcept {
  for (int r = 0; r <= k.rounds; ++r)
    rk[r] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(k.round_keys + 16 * r));
}

VTR_AESNI inline __m128i counter(const std::byte nonce[12], std::uint32_t ctr) noexcept {
  alignas(16) std::byte b[16];
  std::memcpy(b, nonce, 12);
  store_be32(b + 12, ctr);
  return _mm_load_si128(reinterpret_cast<const __m128i*>(b));
}

} // namespace

VTR_AESNI void x86_encrypt_block(const gcm_key& k, const std::byte in[16],
                                 std::byte out[16]) noexcept {
  __m128i rk[15];
  load_keys(k, rk);
  const __m128i s = encrypt(rk, k.rounds, _mm_loadu_si128(reinterpret_cast<const __m128i*>(in)));
  _mm_storeu_si128(reinterpret_cast<__m128i*>(out), s);
}

VTR_AESNI void x86_ctr(const gcm_key& k, const std::byte nonce[12], std::uint32_t ctr,
                       const std::byte* in, std::byte* out, std::size_t n) noexcept {
  __m128i rk[15];
  load_keys(k, rk);
  // Four blocks at a time: the AES rounds of independent blocks overlap in the pipeline.
  while (n >= 64) {
    __m128i s[4];
    for (int b = 0; b < 4; ++b)
      s[b] = _mm_xor_si128(counter(nonce, ctr + b), rk[0]);
    for (int r = 1; r < k.rounds; ++r)
      for (auto& x : s)
        x = _mm_aesenc_si128(x, rk[r]);
    for (int b = 0; b < 4; ++b) {
      s[b] = _mm_aesenclast_si128(s[b], rk[k.rounds]);
      const __m128i d = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + 16 * b));
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 16 * b), _mm_xor_si128(d, s[b]));
    }
    ctr += 4;
    in += 64;
    out += 64;
    n -= 64;
  }
  while (n != 0) {
    alignas(16) std::byte stream[16];
    _mm_store_si128(reinterpret_cast<__m128i*>(stream), encrypt(rk, k.rounds, counter(nonce, ctr)));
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

VTR_AESNI void x86_ghash(const gcm_key& k, u128& y, const std::byte* in,
                         std::size_t blocks) noexcept {
  const __m128i h = _mm_set_epi64x(static_cast<long long>(k.h_hi), static_cast<long long>(k.h_lo));
  const __m128i swap = _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
  __m128i acc = _mm_set_epi64x(static_cast<long long>(y.hi), static_cast<long long>(y.lo));
  for (; blocks != 0; --blocks, in += 16) {
    // The block as a big-endian 128-bit integer.
    const __m128i x = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(in)), swap);
    acc = _mm_xor_si128(acc, x);
    const __m128i lo = _mm_clmulepi64_si128(acc, h, 0x00);
    const __m128i hi = _mm_clmulepi64_si128(acc, h, 0x11);
    const __m128i mid =
        _mm_xor_si128(_mm_clmulepi64_si128(acc, h, 0x01), _mm_clmulepi64_si128(acc, h, 0x10));
    alignas(16) std::uint64_t l[2], m[2], u[2];
    _mm_store_si128(reinterpret_cast<__m128i*>(l), lo);
    _mm_store_si128(reinterpret_cast<__m128i*>(m), mid);
    _mm_store_si128(reinterpret_cast<__m128i*>(u), hi);
    const u128 r = ghash_reduce(u[1], u[0] ^ m[1], l[1] ^ m[0], l[0]);
    acc = _mm_set_epi64x(static_cast<long long>(r.hi), static_cast<long long>(r.lo));
  }
  alignas(16) std::uint64_t out[2];
  _mm_store_si128(reinterpret_cast<__m128i*>(out), acc);
  y = {out[1], out[0]};
}

} // namespace vtr::crypto::detail

#endif
