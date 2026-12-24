// AES (FIPS 197, encryption only: GCM never decrypts with the block cipher) and GCM
// (SP 800-38D): the portable constant-time code, the key schedule every path shares,
// and the dispatch to the accelerated paths the key selected.
//
// Portable AES is bitsliced over 64 lanes: four blocks at once, eight 64-bit words each
// holding one bit of every byte. Lane (row * 4 + column) * 4 + block holds state byte
// (row, column) of that block, so ShiftRows rotates 16-bit row groups and MixColumns
// rotates whole words. The S-box is computed from its definition: the inverse in
// GF(2^8) mod x^8 + x^4 + x^3 + x + 1 as x^254 (an addition chain of 4 multiplications
// and 7 squarings), then the affine map; every gate is a logic operation on whole words.
#include <cstring>
#include <vtr/crypto/detail/aes.hpp>
#include <vtr/crypto/detail/declassify.hpp>

namespace vtr::crypto::detail {

namespace {

using planes = std::uint64_t[8];

// --- Bitsliced GF(2^8) -----------------------------------------------------------------

// c = a * b mod x^8 + x^4 + x^3 + x + 1, lane by lane.
void gf_mul(const planes a, const planes b, planes c) noexcept {
  std::uint64_t t[15] = {};
  for (int i = 0; i < 8; ++i)
    for (int j = 0; j < 8; ++j)
      t[i + j] ^= a[i] & b[j];
  for (int k = 14; k >= 8; --k) { // x^k = x^(k-8) (x^4 + x^3 + x + 1)
    t[k - 4] ^= t[k];
    t[k - 5] ^= t[k];
    t[k - 7] ^= t[k];
    t[k - 8] ^= t[k];
  }
  for (int i = 0; i < 8; ++i)
    c[i] = t[i];
}

void gf_square(const planes a, planes c) noexcept {
  std::uint64_t t[15] = {};
  for (int i = 0; i < 8; ++i)
    t[2 * i] = a[i];
  for (int k = 14; k >= 8; --k) {
    t[k - 4] ^= t[k];
    t[k - 5] ^= t[k];
    t[k - 7] ^= t[k];
    t[k - 8] ^= t[k];
  }
  for (int i = 0; i < 8; ++i)
    c[i] = t[i];
}

// The S-box on every lane: x^254 (the inverse, with 0 mapping to 0), then the affine map
// b_i ^ b_(i+4) ^ b_(i+5) ^ b_(i+6) ^ b_(i+7) ^ c_i with c = 0x63 (FIPS 197 5.1.1).
void sub_bytes(planes q) noexcept {
  planes x2, x3, x6, x12, x15, t, u, x240, x252, inv;
  gf_square(q, x2);
  gf_mul(x2, q, x3);
  gf_square(x3, x6);
  gf_square(x6, x12);
  gf_mul(x12, x3, x15);
  gf_square(x15, t); // x^30
  gf_square(t, u);   // x^60
  gf_square(u, t);   // x^120
  gf_square(t, x240);
  gf_mul(x240, x12, x252);
  gf_mul(x252, x2, inv);
  for (int i = 0; i < 8; ++i) {
    const std::uint64_t c = ((0x63 >> i) & 1) ? ~std::uint64_t{0} : 0;
    q[i] = inv[i] ^ inv[(i + 4) % 8] ^ inv[(i + 5) % 8] ^ inv[(i + 6) % 8] ^ inv[(i + 7) % 8] ^ c;
  }
}

#if !VTR_CRYPTO_AES_GUARANTEED // the portable cipher (the S-box above serves the key schedule)

// --- Layout ------------------------------------------------------------------------------

constexpr unsigned lane(unsigned block, unsigned pos) noexcept {
  return ((pos % 4) * 4 + pos / 4) * 4 + block; // pos = column * 4 + row (FIPS 197 3.4)
}

void pack(const std::byte in[64], planes q) noexcept {
  for (int j = 0; j < 8; ++j)
    q[j] = 0;
  for (unsigned b = 0; b < 4; ++b)
    for (unsigned p = 0; p < 16; ++p) {
      const auto v = static_cast<std::uint64_t>(in[b * 16 + p]);
      const unsigned l = lane(b, p);
      for (unsigned j = 0; j < 8; ++j)
        q[j] |= ((v >> j) & 1) << l;
    }
}

void unpack(const planes q, std::byte out[64]) noexcept {
  for (unsigned b = 0; b < 4; ++b)
    for (unsigned p = 0; p < 16; ++p) {
      const unsigned l = lane(b, p);
      unsigned v = 0;
      for (unsigned j = 0; j < 8; ++j)
        v |= static_cast<unsigned>((q[j] >> l) & 1) << j;
      out[b * 16 + p] = static_cast<std::byte>(v);
    }
}

constexpr std::uint64_t rotr(std::uint64_t x, int n) noexcept { return (x >> n) | (x << (64 - n)); }

// Row r (bits 16r .. 16r + 15, four columns of four lanes) rotates left by r columns:
// the new column c is the old column c + r.
void shift_rows(planes q) noexcept {
  for (int j = 0; j < 8; ++j) {
    std::uint64_t x = q[j];
    for (int r = 1; r < 4; ++r) {
      const std::uint64_t row = (x >> (16 * r)) & 0xffff;
      const std::uint64_t rot = ((row >> (4 * r)) | (row << (16 - 4 * r))) & 0xffff;
      x = (x & ~(std::uint64_t{0xffff} << (16 * r))) | (rot << (16 * r));
    }
    q[j] = x;
  }
}

// b_r = 2 a_r + 3 a_(r+1) + a_(r+2) + a_(r+3) = 2 (a_r + a_(r+1)) + a_(r+1) + a_(r+2) +
// a_(r+3); rotating a word right by 16 bits brings row r + 1 to row r.
void mix_columns(planes q) noexcept {
  planes r1, t;
  for (int j = 0; j < 8; ++j) {
    r1[j] = rotr(q[j], 16);
    t[j] = q[j] ^ r1[j];
  }
  // xtime(t): multiply by x, reducing x^8 into x^4 + x^3 + x + 1.
  const std::uint64_t xt[8] = {t[7], t[0] ^ t[7], t[1], t[2] ^ t[7], t[3] ^ t[7], t[4], t[5], t[6]};
  for (int j = 0; j < 8; ++j)
    q[j] = xt[j] ^ r1[j] ^ rotr(q[j], 32) ^ rotr(q[j], 48);
}

void portable_encrypt4(const gcm_key& k, const std::byte in[64], std::byte out[64]) noexcept {
  planes q;
  pack(in, q);
  for (int j = 0; j < 8; ++j)
    q[j] ^= k.sliced[0][j];
  for (int r = 1; r < k.rounds; ++r) {
    sub_bytes(q);
    shift_rows(q);
    mix_columns(q);
    for (int j = 0; j < 8; ++j)
      q[j] ^= k.sliced[r][j];
  }
  sub_bytes(q);
  shift_rows(q);
  for (int j = 0; j < 8; ++j)
    q[j] ^= k.sliced[k.rounds][j];
  unpack(q, out);
  wipe_object(q);
}

#endif // !VTR_CRYPTO_AES_GUARANTEED

// --- Key schedule (FIPS 197 5.2), constant time on every path -----------------------------

void sub_word(std::byte w[4]) noexcept {
  planes q = {};
  for (unsigned b = 0; b < 4; ++b)
    for (unsigned j = 0; j < 8; ++j)
      q[j] |= ((static_cast<std::uint64_t>(w[b]) >> j) & 1) << b;
  sub_bytes(q);
  for (unsigned b = 0; b < 4; ++b) {
    unsigned v = 0;
    for (unsigned j = 0; j < 8; ++j)
      v |= static_cast<unsigned>((q[j] >> b) & 1) << j;
    w[b] = static_cast<std::byte>(v);
  }
  wipe_object(q);
}

void expand_key(std::span<const std::byte> key, std::byte* rk, int rounds) noexcept {
  static constexpr std::uint8_t rcon[10] = {0x01, 0x02, 0x04, 0x08, 0x10,
                                            0x20, 0x40, 0x80, 0x1b, 0x36};
  const unsigned nk = static_cast<unsigned>(key.size() / 4);
  const unsigned words = 4 * static_cast<unsigned>(rounds + 1);
  std::memcpy(rk, key.data(), key.size());
  for (unsigned i = nk; i < words; ++i) {
    std::byte t[4];
    std::memcpy(t, rk + 4 * (i - 1), 4);
    if (i % nk == 0) {
      const std::byte r0 = t[0];
      t[0] = t[1];
      t[1] = t[2];
      t[2] = t[3];
      t[3] = r0;
      sub_word(t);
      t[0] ^= static_cast<std::byte>(rcon[i / nk - 1]);
    } else if (nk > 6 && i % nk == 4) {
      sub_word(t);
    }
    for (unsigned b = 0; b < 4; ++b)
      rk[4 * i + b] = rk[4 * (i - nk) + b] ^ t[b];
    wipe(t);
  }
}

void counter_block(std::byte out[16], const std::byte nonce[12], std::uint32_t ctr) noexcept {
  std::memcpy(out, nonce, 12);
  store_be32(out + 12, ctr);
}

#if !VTR_CRYPTO_AES_GUARANTEED

// --- Portable GHASH ---------------------------------------------------------------------

// Reduces a 256-bit carry-less product of two u128 (x3 most significant) to the GHASH
// product: shift left by one (the bit-reflected representation), then reduce modulo
// x^128 + x^7 + x^2 + x + 1 (Gueron and Kounavis, "Intel Carry-Less Multiplication
// Instruction and its Usage for Computing the GCM Mode", algorithm 5).
u128 ghash_reduce(std::uint64_t x3, std::uint64_t x2, std::uint64_t x1, std::uint64_t x0) noexcept {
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

// The carry-less product of two 32-bit values. Each operand is split into four with
// every fourth bit kept, so each integer product sums at most 8 terms per position and
// its count (below 16) cannot carry into the next position of the same class: the low
// bit of each kept position is the XOR of its terms.
std::uint64_t clmul32(std::uint32_t a, std::uint32_t b) noexcept {
  constexpr std::uint64_t m0 = 0x1111111111111111, m1 = 0x2222222222222222, m2 = 0x4444444444444444,
                          m3 = 0x8888888888888888;
  const std::uint64_t a0 = a & m0, a1 = a & m1, a2 = a & m2, a3 = a & m3;
  const std::uint64_t b0 = b & m0, b1 = b & m1, b2 = b & m2, b3 = b & m3;
  const std::uint64_t z0 = (a0 * b0) ^ (a1 * b3) ^ (a2 * b2) ^ (a3 * b1);
  const std::uint64_t z1 = (a0 * b1) ^ (a1 * b0) ^ (a2 * b3) ^ (a3 * b2);
  const std::uint64_t z2 = (a0 * b2) ^ (a1 * b1) ^ (a2 * b0) ^ (a3 * b3);
  const std::uint64_t z3 = (a0 * b3) ^ (a1 * b2) ^ (a2 * b1) ^ (a3 * b0);
  return (z0 & m0) | (z1 & m1) | (z2 & m2) | (z3 & m3);
}

u128 clmul64(std::uint64_t a, std::uint64_t b) noexcept {
  const auto a0 = static_cast<std::uint32_t>(a), a1 = static_cast<std::uint32_t>(a >> 32);
  const auto b0 = static_cast<std::uint32_t>(b), b1 = static_cast<std::uint32_t>(b >> 32);
  const std::uint64_t lo = clmul32(a0, b0), hi = clmul32(a1, b1);
  const std::uint64_t mid = clmul32(a0 ^ a1, b0 ^ b1) ^ lo ^ hi;
  return {hi ^ (mid >> 32), lo ^ (mid << 32)};
}

u128 gf128_mul(u128 a, u128 b) noexcept {
  const u128 p0 = clmul64(a.lo, b.lo), p2 = clmul64(a.hi, b.hi);
  u128 p1 = clmul64(a.lo ^ a.hi, b.lo ^ b.hi);
  p1.hi ^= p0.hi ^ p2.hi;
  p1.lo ^= p0.lo ^ p2.lo;
  return ghash_reduce(p2.hi, p2.lo ^ p1.hi, p0.hi ^ p1.lo, p0.lo);
}

void portable_ghash(const gcm_key& k, u128& y, const std::byte* in, std::size_t blocks) noexcept {
  const u128 h{k.h_hi, k.h_lo};
  for (; blocks != 0; --blocks, in += 16) {
    y.hi ^= load_be64(in);
    y.lo ^= load_be64(in + 8);
    y = gf128_mul(y, h);
  }
}

void portable_ctr(const gcm_key& k, const std::byte nonce[12], std::uint32_t ctr,
                  const std::byte* in, std::byte* out, std::size_t n) noexcept {
  std::byte blocks[64], stream[64];
  while (n != 0) {
    for (unsigned b = 0; b < 4; ++b)
      counter_block(blocks + 16 * b, nonce, ctr + b);
    portable_encrypt4(k, blocks, stream);
    const std::size_t take = n < 64 ? n : 64;
    for (std::size_t i = 0; i < take; ++i)
      out[i] = in[i] ^ stream[i];
    in += take;
    out += take;
    n -= take;
    ctr += 4;
  }
  wipe(stream);
}

#endif // !VTR_CRYPTO_AES_GUARANTEED

// --- Dispatch -------------------------------------------------------------------------------
// With the instructions guaranteed, every key is accelerated and there is nothing to
// choose; otherwise the key's implementation picks.

#if VTR_CRYPTO_AES_GUARANTEED && defined(__x86_64__)
#define VTR_AES_ACCEL(fn) x86_##fn
#elif VTR_CRYPTO_AES_GUARANTEED
#define VTR_AES_ACCEL(fn) arm_##fn
#endif

void ctr(const gcm_key& k, const std::byte nonce[12], std::uint32_t c, const std::byte* in,
         std::byte* out, std::size_t n) noexcept {
#if VTR_CRYPTO_AES_GUARANTEED
  return VTR_AES_ACCEL(ctr)(k, nonce, c, in, out, n);
#else
  switch (k.impl) {
#if defined(__x86_64__)
  case gcm_impl::x86:
    return x86_ctr(k, nonce, c, in, out, n);
#endif
#if defined(__aarch64__)
  case gcm_impl::arm:
    return arm_ctr(k, nonce, c, in, out, n);
#endif
  default:
    return portable_ctr(k, nonce, c, in, out, n);
  }
#endif
}

void ghash_blocks(const gcm_key& k, u128& y, const std::byte* in, std::size_t blocks) noexcept {
#if VTR_CRYPTO_AES_GUARANTEED
  return VTR_AES_ACCEL(ghash)(k, y, in, blocks);
#else
  switch (k.impl) {
#if defined(__x86_64__)
  case gcm_impl::x86:
    return x86_ghash(k, y, in, blocks);
#endif
#if defined(__aarch64__)
  case gcm_impl::arm:
    return arm_ghash(k, y, in, blocks);
#endif
  default:
    return portable_ghash(k, y, in, blocks);
  }
#endif
}

// GHASH over `data` zero-padded to a whole number of blocks.
void ghash_padded(const gcm_key& k, u128& y, std::span<const std::byte> data) noexcept {
  const std::size_t whole = data.size() / 16;
  if (whole != 0)
    ghash_blocks(k, y, data.data(), whole);
  if (const std::size_t rest = data.size() % 16; rest != 0) {
    std::byte last[16] = {};
    std::memcpy(last, data.data() + 16 * whole, rest);
    ghash_blocks(k, y, last, 1);
    wipe(last);
  }
}

// The tag: GHASH(H, A, C) xor E(K, J0), J0 = nonce || 1 (SP 800-38D 7.1, 96-bit IV).
std::array<std::byte, 16> gcm_tag(const gcm_key& k, std::span<const std::byte, 12> nonce,
                                  std::span<const std::byte> aad,
                                  std::span<const std::byte> ct) noexcept {
  u128 y{0, 0};
  ghash_padded(k, y, aad);
  ghash_padded(k, y, ct);
  std::byte lengths[16];
  store_be64(lengths, std::uint64_t{aad.size()} * 8);
  store_be64(lengths + 8, std::uint64_t{ct.size()} * 8);
  ghash_blocks(k, y, lengths, 1);
  std::byte j0[16], mask[16];
  counter_block(j0, nonce.data(), 1);
  aes_encrypt_block(k, j0, mask);
  std::array<std::byte, 16> tag;
  store_be64(tag.data(), y.hi);
  store_be64(tag.data() + 8, y.lo);
  for (int i = 0; i < 16; ++i)
    tag[i] ^= mask[i];
  wipe(mask);
  return tag;
}

} // namespace

void aes_encrypt_block(const gcm_key& k, const std::byte in[16], std::byte out[16]) noexcept {
#if VTR_CRYPTO_AES_GUARANTEED
  return VTR_AES_ACCEL(encrypt_block)(k, in, out);
#else
  switch (k.impl) {
#if defined(__x86_64__)
  case gcm_impl::x86:
    return x86_encrypt_block(k, in, out);
#endif
#if defined(__aarch64__)
  case gcm_impl::arm:
    return arm_encrypt_block(k, in, out);
#endif
  default: {
    std::byte four[64] = {}, enc[64];
    std::memcpy(four, in, 16);
    portable_encrypt4(k, four, enc);
    std::memcpy(out, enc, 16);
    wipe(enc);
    return;
  }
  }
#endif
}

void gcm_init(gcm_key& k, std::span<const std::byte> key, cpu_features f) noexcept {
  k.rounds = key.size() == 32 ? 14 : 10;
  expand_key(key, k.round_keys, k.rounds);
#if VTR_CRYPTO_AES_GUARANTEED
  (void)f; // the target has the instructions
#if defined(__x86_64__)
  k.impl = gcm_impl::x86;
#else
  k.impl = gcm_impl::arm;
#endif
#else
  k.impl = gcm_impl::portable;
#if defined(__x86_64__)
  if (f.aes && f.clmul)
    k.impl = gcm_impl::x86;
#elif defined(__aarch64__)
  if (f.aes && f.clmul)
    k.impl = gcm_impl::arm;
#else
  (void)f;
#endif
  // The portable round keys: each round key replicated over the four blocks, bitsliced.
  for (int r = 0; r <= k.rounds; ++r) {
    std::byte four[64];
    for (int b = 0; b < 4; ++b)
      std::memcpy(four + 16 * b, k.round_keys + 16 * r, 16);
    pack(four, k.sliced[r]);
    wipe(four);
  }
#endif
  const std::byte zero[16] = {};
  std::byte h[16];
  aes_encrypt_block(k, zero, h);
  k.h_hi = load_be64(h);
  k.h_lo = load_be64(h + 8);
  wipe(h);
}

bool gcm_seal(const gcm_key& k, std::span<const std::byte, 12> nonce,
              std::span<const std::byte> aad, std::span<const std::byte> plaintext,
              std::span<std::byte> out) noexcept {
  if (plaintext.size() > aes_gcm<16>::max_message || out.size() != plaintext.size() + 16 ||
      !in_place_or_apart(plaintext, out) || !apart(aad, out) || !apart(nonce, out))
    return false;
  if (!plaintext.empty())
    ctr(k, nonce.data(), 2, plaintext.data(), out.data(), plaintext.size());
  const auto tag = gcm_tag(k, nonce, aad, out.first(plaintext.size()));
  std::memcpy(out.data() + plaintext.size(), tag.data(), 16);
  return true;
}

bool gcm_open(const gcm_key& k, std::span<const std::byte, 12> nonce,
              std::span<const std::byte> aad, std::span<const std::byte> sealed,
              std::span<std::byte> out) noexcept {
  if (sealed.size() < 16 || sealed.size() - 16 > aes_gcm<16>::max_message ||
      out.size() != sealed.size() - 16 || !in_place_or_apart(sealed, out))
    return false;
  const auto ct = sealed.first(out.size());
  const auto tag = gcm_tag(k, nonce, aad, ct);
  bool valid = equal(tag, sealed.subspan(out.size()));
  declassify(valid); // accept or reject is public
  if (!valid)
    return false;
  if (!ct.empty())
    ctr(k, nonce.data(), 2, ct.data(), out.data(), ct.size());
  return true;
}

} // namespace vtr::crypto::detail
