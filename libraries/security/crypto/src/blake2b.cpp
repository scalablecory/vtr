// BLAKE2b's compression function and blocks (RFC 7693 sections 2 and 3).
#include <algorithm>
#include <bit>
#include <cstring>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/blake2b.hpp>

namespace vtr::crypto::detail {

namespace {

// Section 2.6: SHA-512's.
constexpr std::uint64_t iv[8] = {0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b,
                                 0xa54ff53a5f1d36f1, 0x510e527fade682d1, 0x9b05688c2b3e6c1f,
                                 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179};

// Section 2.7. Rounds 10 and 11 use rows 0 and 1 again.
constexpr std::uint8_t sigma[10][16] = {{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
                                        {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
                                        {11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4},
                                        {7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8},
                                        {9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13},
                                        {2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9},
                                        {12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11},
                                        {13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10},
                                        {6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5},
                                        {10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0}};

// Section 3.1.
void mix(std::uint64_t (&v)[16], int a, int b, int c, int d, std::uint64_t x,
         std::uint64_t y) noexcept {
  v[a] += v[b] + x;
  v[d] = std::rotr(v[d] ^ v[a], 32);
  v[c] += v[d];
  v[b] = std::rotr(v[b] ^ v[c], 24);
  v[a] += v[b] + y;
  v[d] = std::rotr(v[d] ^ v[a], 16);
  v[c] += v[d];
  v[b] = std::rotr(v[b] ^ v[c], 63);
}

// Section 3.2, F: `length` counts the bytes up to the end of this block's message.
void compress(std::uint64_t (&h)[8], const std::byte* in, std::uint64_t length,
              bool last) noexcept {
  std::uint64_t m[16], v[16];
  for (int i = 0; i < 16; ++i)
    m[i] = load_le64(in + 8 * i);
  std::copy_n(h, 8, v);
  std::copy_n(iv, 8, v + 8);
  v[12] ^= length;
  if (last)
    v[14] = ~v[14];
  for (int round = 0; round < 12; ++round) {
    const auto& s = sigma[round % 10];
    mix(v, 0, 4, 8, 12, m[s[0]], m[s[1]]);
    mix(v, 1, 5, 9, 13, m[s[2]], m[s[3]]);
    mix(v, 2, 6, 10, 14, m[s[4]], m[s[5]]);
    mix(v, 3, 7, 11, 15, m[s[6]], m[s[7]]);
    mix(v, 0, 5, 10, 15, m[s[8]], m[s[9]]);
    mix(v, 1, 6, 11, 12, m[s[10]], m[s[11]]);
    mix(v, 2, 7, 8, 13, m[s[12]], m[s[13]]);
    mix(v, 3, 4, 9, 14, m[s[14]], m[s[15]]);
  }
  for (int i = 0; i < 8; ++i)
    h[i] ^= v[i] ^ v[i + 8];
  wipe_object(m); // the message, which may be a key or a passphrase
  wipe_object(v);
}

} // namespace

blake2b_state::blake2b_state(std::size_t size, std::span<const std::byte> key) noexcept {
  VTR_ASSERT(size >= 1 && size <= max_size && key.size() <= max_size);
  std::copy_n(iv, 8, h_);
  h_[0] ^= 0x01010000 ^ (std::uint64_t(key.size()) << 8) ^ size; // section 2.5
  if (!key.empty()) { // a block of its own, filled up with zeros
    std::ranges::copy(key, buffer_);
    used_ = block_size;
    length_ = block_size;
  }
}

void blake2b_state::update(std::span<const std::byte> in) noexcept {
  while (!in.empty()) {
    if (used_ == block_size) { // and more follows, so it is not the last
      compress(h_, buffer_, length_, false);
      std::ranges::fill(buffer_, std::byte{});
      used_ = 0;
    }
    const std::size_t take = std::min(in.size(), block_size - used_);
    std::copy_n(in.begin(), take, buffer_ + used_);
    used_ += take;
    length_ += take;
    in = in.subspan(take);
  }
}

void blake2b_state::finish(std::span<std::byte> out) const noexcept {
  VTR_ASSERT(out.size() <= max_size);
  std::uint64_t h[8];
  std::copy_n(h_, 8, h);
  compress(h, buffer_, length_, true);
  std::byte whole[max_size];
  for (int i = 0; i < 8; ++i)
    store_le64(whole + 8 * i, h[i]);
  std::copy_n(whole, out.size(), out.begin());
  wipe_object(h);
  wipe(whole);
}

} // namespace vtr::crypto::detail
