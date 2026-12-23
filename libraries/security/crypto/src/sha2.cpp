// SHA-2 compression and padding (FIPS 180-4, sections 5.1, 6.2 and 6.4). The round
// constants were computed exactly (fractional parts of the cube roots of the first 80
// primes, integer arithmetic) and checked against the CAVP vectors in the tests.
#include <cstring>
#include <vtr/crypto/sha2.hpp>

namespace vtr::crypto {

namespace {

constexpr std::uint32_t k256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

constexpr std::uint64_t k512[80] = {
    0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f, 0xe9b5dba58189dbbc,
    0x3956c25bf348b538, 0x59f111f1b605d019, 0x923f82a4af194f9b, 0xab1c5ed5da6d8118,
    0xd807aa98a3030242, 0x12835b0145706fbe, 0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2,
    0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235, 0xc19bf174cf692694,
    0xe49b69c19ef14ad2, 0xefbe4786384f25e3, 0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65,
    0x2de92c6f592b0275, 0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5,
    0x983e5152ee66dfab, 0xa831c66d2db43210, 0xb00327c898fb213f, 0xbf597fc7beef0ee4,
    0xc6e00bf33da88fc2, 0xd5a79147930aa725, 0x06ca6351e003826f, 0x142929670a0e6e70,
    0x27b70a8546d22ffc, 0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed, 0x53380d139d95b3df,
    0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6, 0x92722c851482353b,
    0xa2bfe8a14cf10364, 0xa81a664bbc423001, 0xc24b8b70d0f89791, 0xc76c51a30654be30,
    0xd192e819d6ef5218, 0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8,
    0x19a4c116b8d2d0c8, 0x1e376c085141ab53, 0x2748774cdf8eeb99, 0x34b0bcb5e19b48a8,
    0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb, 0x5b9cca4f7763e373, 0x682e6ff3d6b2b8a3,
    0x748f82ee5defb2fc, 0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec,
    0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915, 0xc67178f2e372532b,
    0xca273eceea26619c, 0xd186b8c721c0c207, 0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178,
    0x06f067aa72176fba, 0x0a637dc5a2c898a6, 0x113f9804bef90dae, 0x1b710b35131c471b,
    0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc, 0x431d67c49c100d4c,
    0x4cc5d4becb3e42b6, 0x597f299cfc657e2a, 0x5fcb6fab3ad6faec, 0x6c44198c4a475817,
};

constexpr std::uint32_t rotr32(std::uint32_t x, int n) noexcept {
  return (x >> n) | (x << (32 - n));
}
constexpr std::uint64_t rotr64(std::uint64_t x, int n) noexcept {
  return (x >> n) | (x << (64 - n));
}

// Zeroes a message schedule, which may hold a key, as wipe does but a word at a time: it is
// an eighth of a short message's time by octets.
template <class Word, std::size_t N>
void wipe_schedule(Word (&w)[N]) noexcept {
  volatile Word* p = w;
  for (std::size_t i = 0; i < N; ++i)
    p[i] = 0;
}

// The common buffering of both families: fill the partial block, compress whole blocks
// straight from the input, keep the tail.
template <std::size_t Block, class Compress, class State>
void absorb(State* state, std::byte* buffer, std::uint64_t& length, std::span<const std::byte> in,
            Compress compress) noexcept {
  std::size_t used = static_cast<std::size_t>(length % Block);
  if (in.empty())
    return; // (an empty span's data() may be null, which memcpy may not be given)
  length += in.size();
  const std::byte* p = in.data();
  std::size_t n = in.size();
  if (used != 0) {
    const std::size_t take = n < Block - used ? n : Block - used;
    std::memcpy(buffer + used, p, take);
    used += take;
    p += take;
    n -= take;
    if (used < Block)
      return;
    compress(state, buffer, 1);
  }
  if (n >= Block) {
    compress(state, p, n / Block);
    p += n / Block * Block;
    n %= Block;
  }
  if (n != 0)
    std::memcpy(buffer, p, n);
}

// Pads per FIPS 180-4 5.1: 0x80, zeros, and the bit length big-endian in the last
// `LenBytes` bytes of the block (8 for SHA-256, 16 for SHA-512).
template <std::size_t Block, std::size_t LenBytes, class Compress, class State>
void pad(State* state, const std::byte* buffer, std::uint64_t length, Compress compress) noexcept {
  std::byte last[2 * Block] = {};
  const std::size_t used = static_cast<std::size_t>(length % Block);
  std::memcpy(last, buffer, used);
  last[used] = std::byte{0x80};
  const std::size_t total = used + 1 + LenBytes <= Block ? Block : 2 * Block;
  // The bit length: length * 8, whose top 3 bits spill into the next byte up.
  store_be64(last + total - 8, length << 3);
  if constexpr (LenBytes == 16)
    store_be64(last + total - 16, length >> 61);
  compress(state, last, total / Block);
  wipe(last);
}

} // namespace

void detail::sha256_compress(std::uint32_t state[8], const std::byte* in,
                             std::size_t blocks) noexcept {
  std::uint32_t w[64]; // each block writes all of it, so one wipe after the last is enough
  for (; blocks != 0; --blocks, in += 64) {
    for (int i = 0; i < 16; ++i)
      w[i] = load_be32(in + 4 * i);
    for (int i = 16; i < 64; ++i) {
      const std::uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const std::uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    std::uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; ++i) {
      const std::uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
      const std::uint32_t ch = (e & f) ^ (~e & g);
      const std::uint32_t t1 = h + s1 + ch + k256[i] + w[i];
      const std::uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t t2 = s0 + maj;
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
  }
  wipe_schedule(w);
}

void detail::sha512_compress(std::uint64_t state[8], const std::byte* in,
                             std::size_t blocks) noexcept {
  std::uint64_t w[80];
  for (; blocks != 0; --blocks, in += 128) {
    for (int i = 0; i < 16; ++i)
      w[i] = load_be64(in + 8 * i);
    for (int i = 16; i < 80; ++i) {
      const std::uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
      const std::uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::uint64_t a = state[0], b = state[1], c = state[2], d = state[3];
    std::uint64_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 80; ++i) {
      const std::uint64_t s1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
      const std::uint64_t ch = (e & f) ^ (~e & g);
      const std::uint64_t t1 = h + s1 + ch + k512[i] + w[i];
      const std::uint64_t s0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
      const std::uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint64_t t2 = s0 + maj;
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
  }
  wipe_schedule(w);
}

void sha256::update(std::span<const std::byte> in) noexcept {
  absorb<block_size>(state_, buffer_, length_, in, detail::sha256_compress);
}

sha256::digest sha256::finish() const noexcept {
  std::uint32_t s[8];
  std::memcpy(s, state_, sizeof s);
  pad<block_size, 8>(s, buffer_, length_, detail::sha256_compress);
  digest out;
  for (int i = 0; i < 8; ++i)
    store_be32(out.data() + 4 * i, s[i]);
  wipe(std::span<std::byte>(reinterpret_cast<std::byte*>(s), sizeof s));
  return out;
}

template <std::size_t Digest>
void sha512_family<Digest>::update(std::span<const std::byte> in) noexcept {
  absorb<block_size>(state_, buffer_, length_, in, detail::sha512_compress);
}

template <std::size_t Digest>
typename sha512_family<Digest>::digest sha512_family<Digest>::finish() const noexcept {
  std::uint64_t s[8];
  std::memcpy(s, state_, sizeof s);
  pad<block_size, 16>(s, buffer_, length_, detail::sha512_compress);
  std::byte full[64];
  for (int i = 0; i < 8; ++i)
    store_be64(full + 8 * i, s[i]);
  digest out;
  std::memcpy(out.data(), full, Digest);
  wipe(full);
  wipe(std::span<std::byte>(reinterpret_cast<std::byte*>(s), sizeof s));
  return out;
}

template class sha512_family<64>;
template class sha512_family<48>;

} // namespace vtr::crypto
