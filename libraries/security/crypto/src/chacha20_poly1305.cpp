// ChaCha20 (RFC 8439 2.1 to 2.4), Poly1305 (2.5) and the AEAD construction (2.8).
#include <cstring>
#include <vtr/crypto/chacha20_poly1305.hpp>
#include <vtr/crypto/detail/declassify.hpp>

namespace vtr::crypto {

namespace {

constexpr std::uint32_t rotl(std::uint32_t x, int n) noexcept { return (x << n) | (x >> (32 - n)); }

constexpr void quarter(std::uint32_t& a, std::uint32_t& b, std::uint32_t& c,
                       std::uint32_t& d) noexcept {
  a += b;
  d ^= a;
  d = rotl(d, 16);
  c += d;
  b ^= c;
  b = rotl(b, 12);
  a += b;
  d ^= a;
  d = rotl(d, 8);
  c += d;
  b ^= c;
  b = rotl(b, 7);
}

void block_words(const std::uint32_t in[16], std::uint32_t out[16]) noexcept {
  std::uint32_t x[16];
  std::memcpy(x, in, sizeof x);
  for (int i = 0; i < 10; ++i) {
    quarter(x[0], x[4], x[8], x[12]);
    quarter(x[1], x[5], x[9], x[13]);
    quarter(x[2], x[6], x[10], x[14]);
    quarter(x[3], x[7], x[11], x[15]);
    quarter(x[0], x[5], x[10], x[15]);
    quarter(x[1], x[6], x[11], x[12]);
    quarter(x[2], x[7], x[8], x[13]);
    quarter(x[3], x[4], x[9], x[14]);
  }
  for (int i = 0; i < 16; ++i)
    out[i] = x[i] + in[i];
  wipe_object(x);
}

void init_state(std::uint32_t s[16], std::span<const std::byte, 32> key,
                std::span<const std::byte, 12> nonce, std::uint32_t counter) noexcept {
  s[0] = 0x61707865; // "expand 32-byte k"
  s[1] = 0x3320646e;
  s[2] = 0x79622d32;
  s[3] = 0x6b206574;
  for (int i = 0; i < 8; ++i)
    s[4 + i] = load_le32(key.data() + 4 * i);
  s[12] = counter;
  for (int i = 0; i < 3; ++i)
    s[13 + i] = load_le32(nonce.data() + 4 * i);
}

constexpr std::uint32_t mask26 = 0x3ffffff;

} // namespace

void chacha20_block(std::span<const std::byte, 32> key, std::span<const std::byte, 12> nonce,
                    std::uint32_t counter, std::span<std::byte, 64> out) noexcept {
  std::uint32_t s[16], k[16];
  init_state(s, key, nonce, counter);
  block_words(s, k);
  for (int i = 0; i < 16; ++i)
    store_le32(out.data() + 4 * i, k[i]);
  wipe_object(s);
  wipe_object(k);
}

void chacha20_xor(std::span<const std::byte, 32> key, std::span<const std::byte, 12> nonce,
                  std::uint32_t counter, std::span<const std::byte> in,
                  std::span<std::byte> out) noexcept {
  std::uint32_t s[16], k[16];
  init_state(s, key, nonce, counter);
  std::byte stream[64];
  for (std::size_t off = 0; off < in.size(); off += 64) {
    block_words(s, k);
    ++s[12];
    for (int i = 0; i < 16; ++i)
      store_le32(stream + 4 * i, k[i]);
    const std::size_t n = in.size() - off < 64 ? in.size() - off : 64;
    for (std::size_t i = 0; i < n; ++i)
      out[off + i] = in[off + i] ^ stream[i];
  }
  wipe_object(s);
  wipe_object(k);
  wipe(stream);
}

poly1305::poly1305(std::span<const std::byte, 32> key) noexcept {
  // r is the first half with the clamp of RFC 8439 2.5 (top four bits of bytes 3, 7, 11
  // and 15 clear, bottom two bits of bytes 4, 8 and 12 clear), split into 26-bit limbs.
  const std::uint32_t w0 = load_le32(key.data()) & 0x0fffffff;
  const std::uint32_t w1 = load_le32(key.data() + 4) & 0x0ffffffc;
  const std::uint32_t w2 = load_le32(key.data() + 8) & 0x0ffffffc;
  const std::uint32_t w3 = load_le32(key.data() + 12) & 0x0ffffffc;
  r_[0] = w0 & mask26;
  r_[1] = ((w0 >> 26) | (w1 << 6)) & mask26;
  r_[2] = ((w1 >> 20) | (w2 << 12)) & mask26;
  r_[3] = ((w2 >> 14) | (w3 << 18)) & mask26;
  r_[4] = w3 >> 8;
  for (int i = 0; i < 4; ++i)
    pad_[i] = load_le32(key.data() + 16 + 4 * i);
}

// h = (h + m) * r mod 2^130 - 5 for each 16-byte block; `hibit` is the 2^128 bit of the
// block (set for full blocks, clear for the final padded one, which carries its own 1).
void poly1305::blocks(const std::byte* m, std::size_t n, std::uint32_t hibit) noexcept {
  const std::uint64_t r0 = r_[0], r1 = r_[1], r2 = r_[2], r3 = r_[3], r4 = r_[4];
  // 2^130 = 5 (mod p): a product landing at limb 5 + i wraps to limb i times 5.
  const std::uint64_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
  std::uint32_t h0 = h_[0], h1 = h_[1], h2 = h_[2], h3 = h_[3], h4 = h_[4];
  for (; n >= 16; n -= 16, m += 16) {
    const std::uint32_t t0 = load_le32(m), t1 = load_le32(m + 4), t2 = load_le32(m + 8),
                        t3 = load_le32(m + 12);
    h0 += t0 & mask26;
    h1 += ((t0 >> 26) | (t1 << 6)) & mask26;
    h2 += ((t1 >> 20) | (t2 << 12)) & mask26;
    h3 += ((t2 >> 14) | (t3 << 18)) & mask26;
    h4 += (t3 >> 8) | hibit;

    const std::uint64_t d0 = h0 * r0 + h1 * s4 + h2 * s3 + h3 * s2 + h4 * s1;
    std::uint64_t d1 = h0 * r1 + h1 * r0 + h2 * s4 + h3 * s3 + h4 * s2;
    std::uint64_t d2 = h0 * r2 + h1 * r1 + h2 * r0 + h3 * s4 + h4 * s3;
    std::uint64_t d3 = h0 * r3 + h1 * r2 + h2 * r1 + h3 * r0 + h4 * s4;
    std::uint64_t d4 = h0 * r4 + h1 * r3 + h2 * r2 + h3 * r1 + h4 * r0;

    h0 = static_cast<std::uint32_t>(d0) & mask26;
    d1 += d0 >> 26;
    h1 = static_cast<std::uint32_t>(d1) & mask26;
    d2 += d1 >> 26;
    h2 = static_cast<std::uint32_t>(d2) & mask26;
    d3 += d2 >> 26;
    h3 = static_cast<std::uint32_t>(d3) & mask26;
    d4 += d3 >> 26;
    h4 = static_cast<std::uint32_t>(d4) & mask26;
    h0 += static_cast<std::uint32_t>(d4 >> 26) * 5;
    h1 += h0 >> 26;
    h0 &= mask26;
  }
  h_[0] = h0;
  h_[1] = h1;
  h_[2] = h2;
  h_[3] = h3;
  h_[4] = h4;
}

void poly1305::update(std::span<const std::byte> in) noexcept {
  if (in.empty())
    return; // (an empty span's data() may be null, which memcpy may not be given)
  const std::byte* p = in.data();
  std::size_t n = in.size();
  if (used_ != 0) {
    const std::size_t take = n < 16 - used_ ? n : 16 - used_;
    std::memcpy(buffer_ + used_, p, take);
    used_ += take;
    p += take;
    n -= take;
    if (used_ < 16)
      return;
    blocks(buffer_, 16, 1u << 24);
    used_ = 0;
  }
  if (n >= 16) {
    blocks(p, n & ~std::size_t{15}, 1u << 24);
    p += n & ~std::size_t{15};
    n &= 15;
  }
  if (n != 0) {
    std::memcpy(buffer_, p, n);
    used_ = n;
  }
}

void poly1305::pad16() noexcept {
  if (used_ == 0)
    return;
  std::memset(buffer_ + used_, 0, 16 - used_);
  blocks(buffer_, 16, 1u << 24);
  used_ = 0;
}

std::array<std::byte, 16> poly1305::finish() noexcept {
  if (used_ != 0) {
    // The last partial block: its bytes, a 1, then zeros; no 2^128 bit.
    buffer_[used_] = std::byte{1};
    std::memset(buffer_ + used_ + 1, 0, 15 - used_);
    blocks(buffer_, 16, 0);
    used_ = 0;
  }
  std::uint32_t h0 = h_[0], h1 = h_[1], h2 = h_[2], h3 = h_[3], h4 = h_[4];
  // Carry fully.
  h2 += h1 >> 26;
  h1 &= mask26;
  h3 += h2 >> 26;
  h2 &= mask26;
  h4 += h3 >> 26;
  h3 &= mask26;
  h0 += (h4 >> 26) * 5;
  h4 &= mask26;
  h1 += h0 >> 26;
  h0 &= mask26;
  // g = h - p = h + 5 - 2^130; take g when it did not borrow (h >= p), without branching.
  std::uint32_t g0 = h0 + 5;
  std::uint32_t g1 = h1 + (g0 >> 26);
  g0 &= mask26;
  std::uint32_t g2 = h2 + (g1 >> 26);
  g1 &= mask26;
  std::uint32_t g3 = h3 + (g2 >> 26);
  g2 &= mask26;
  std::uint32_t g4 = h4 + (g3 >> 26) - (1u << 26);
  g3 &= mask26;
  const std::uint32_t take_g = (g4 >> 31) - 1; // all ones when g4 did not go negative
  h0 = (h0 & ~take_g) | (g0 & take_g);
  h1 = (h1 & ~take_g) | (g1 & take_g);
  h2 = (h2 & ~take_g) | (g2 & take_g);
  h3 = (h3 & ~take_g) | (g3 & take_g);
  h4 = (h4 & ~take_g) | (g4 & take_g);
  // h mod 2^128, plus the pad s, mod 2^128.
  const std::uint32_t w0 = h0 | (h1 << 26);
  const std::uint32_t w1 = (h1 >> 6) | (h2 << 20);
  const std::uint32_t w2 = (h2 >> 12) | (h3 << 14);
  const std::uint32_t w3 = (h3 >> 18) | (h4 << 8);
  std::uint64_t f = std::uint64_t{w0} + pad_[0];
  std::array<std::byte, 16> tag;
  store_le32(tag.data(), static_cast<std::uint32_t>(f));
  f = std::uint64_t{w1} + pad_[1] + (f >> 32);
  store_le32(tag.data() + 4, static_cast<std::uint32_t>(f));
  f = std::uint64_t{w2} + pad_[2] + (f >> 32);
  store_le32(tag.data() + 8, static_cast<std::uint32_t>(f));
  f = std::uint64_t{w3} + pad_[3] + (f >> 32);
  store_le32(tag.data() + 12, static_cast<std::uint32_t>(f));
  return tag;
}

chacha20_poly1305::chacha20_poly1305(std::span<const std::byte, 32> key) noexcept {
  std::memcpy(key_, key.data(), sizeof key_);
}

// RFC 8439 2.8: the one-time Poly1305 key is block 0 of the key stream; the MAC covers
// aad, padding, ciphertext, padding, and the two lengths as 64-bit little-endian.
std::array<std::byte, 16>
chacha20_poly1305::tag(std::span<const std::byte, 12> nonce, std::span<const std::byte> aad,
                       std::span<const std::byte> ciphertext) const noexcept {
  std::byte otk[64];
  chacha20_block(std::span<const std::byte, 32>(key_), nonce, 0, otk);
  poly1305 mac(std::span<const std::byte, 32>(otk, 32));
  wipe(otk);
  mac.update(aad);
  mac.pad16();
  mac.update(ciphertext);
  mac.pad16();
  std::byte lengths[16];
  store_le64(lengths, aad.size());
  store_le64(lengths + 8, ciphertext.size());
  mac.update(lengths);
  return mac.finish();
}

bool chacha20_poly1305::seal(std::span<const std::byte, 12> nonce, std::span<const std::byte> aad,
                             std::span<const std::byte> plaintext,
                             std::span<std::byte> out) const noexcept {
  if (plaintext.size() > max_message || out.size() != plaintext.size() + tag_size ||
      !detail::in_place_or_apart(plaintext, out) || !detail::apart(aad, out) ||
      !detail::apart(nonce, out))
    return false;
  const auto ct = out.first(plaintext.size());
  chacha20_xor(std::span<const std::byte, 32>(key_), nonce, 1, plaintext, ct);
  const auto t = tag(nonce, aad, ct);
  std::memcpy(out.data() + plaintext.size(), t.data(), tag_size);
  return true;
}

bool chacha20_poly1305::genuine(std::span<const std::byte, 12> nonce,
                                std::span<const std::byte> aad,
                                std::span<const std::byte> sealed) const noexcept {
  const std::size_t size = sealed.size() - tag_size;
  const auto t = tag(nonce, aad, sealed.first(size));
  bool valid = equal(t, sealed.subspan(size));
  detail::declassify(valid); // accept or reject is public
  return valid;
}

bool chacha20_poly1305::open(std::span<const std::byte, 12> nonce, std::span<const std::byte> aad,
                             std::span<const std::byte> sealed,
                             std::span<std::byte> out) const noexcept {
  if (sealed.size() < tag_size || sealed.size() - tag_size > max_message ||
      out.size() != sealed.size() - tag_size || !detail::in_place_or_apart(sealed, out))
    return false;
  if (!genuine(nonce, aad, sealed))
    return false;
  chacha20_xor(std::span<const std::byte, 32>(key_), nonce, 1, sealed.first(out.size()), out);
  return true;
}

} // namespace vtr::crypto
