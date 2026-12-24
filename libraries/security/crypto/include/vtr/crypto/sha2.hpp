// SHA-256, SHA-384 and SHA-512 (FIPS 180-4). Incremental, no allocation; the state is
// wiped when the object dies (an HMAC's keyed state is a secret).
//
// The compression functions are in src/sha2.cpp. Message lengths are counted in bytes in
// 64 bits (FIPS 180-4 allows up to 2^64 - 1 bits for SHA-256 and 2^128 - 1 for SHA-512;
// a message of 2^61 bytes or more is outside what this counts, which no caller reaches).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/input.hpp>

namespace vtr::crypto {

namespace detail {
// Compress `blocks` 64-byte blocks of `in` into `state`.
void sha256_compress(std::uint32_t state[8], const std::byte* in, std::size_t blocks) noexcept;
// Compress `blocks` 128-byte blocks of `in` into `state`.
void sha512_compress(std::uint64_t state[8], const std::byte* in, std::size_t blocks) noexcept;
} // namespace detail

class sha256 {
public:
  static constexpr std::size_t block_size = 64;
  static constexpr std::size_t digest_size = 32;
  using digest = std::array<std::byte, digest_size>;

  sha256() noexcept = default;
  sha256(const sha256&) noexcept = default;
  sha256& operator=(const sha256&) noexcept = default;
  ~sha256() { wipe_object(*this); }

  void update(std::span<const std::byte> in) noexcept;
  [[nodiscard]] digest finish() const noexcept;

  static digest hash(std::span<const std::byte> in) noexcept {
    sha256 h;
    h.update(in);
    return h.finish();
  }
  template <text T>
  static digest hash(const T& in) noexcept {
    return hash(bytes_of(in));
  }

private:
  std::uint32_t state_[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                             0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::uint64_t length_ = 0; // bytes hashed so far
  std::byte buffer_[block_size]{};
};

// SHA-512 and SHA-384 share the compression function; they differ in the initial value
// and in how much of the final state is output.
template <std::size_t Digest>
class sha512_family {
public:
  static constexpr std::size_t block_size = 128;
  static constexpr std::size_t digest_size = Digest;
  using digest = std::array<std::byte, digest_size>;

  sha512_family() noexcept = default;
  sha512_family(const sha512_family&) noexcept = default;
  sha512_family& operator=(const sha512_family&) noexcept = default;
  ~sha512_family() { wipe_object(*this); }

  void update(std::span<const std::byte> in) noexcept;
  [[nodiscard]] digest finish() const noexcept;

  static digest hash(std::span<const std::byte> in) noexcept {
    sha512_family h;
    h.update(in);
    return h.finish();
  }
  template <text T>
  static digest hash(const T& in) noexcept {
    return hash(bytes_of(in));
  }

private:
  static constexpr std::uint64_t iv512[8] = {
      0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1,
      0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179};
  static constexpr std::uint64_t iv384[8] = {
      0xcbbb9d5dc1059ed8, 0x629a292a367cd507, 0x9159015a3070dd17, 0x152fecd8f70e5939,
      0x67332667ffc00b31, 0x8eb44a8768581511, 0xdb0c2e0d64f98fa7, 0x47b5481dbefa4fa4};
  static_assert(Digest == 64 || Digest == 48);
  static constexpr const std::uint64_t (&iv)[8] = Digest == 64 ? iv512 : iv384;

  std::uint64_t state_[8] = {iv[0], iv[1], iv[2], iv[3], iv[4], iv[5], iv[6], iv[7]};
  std::uint64_t length_ = 0;
  std::byte buffer_[block_size]{};
};

using sha512 = sha512_family<64>;
using sha384 = sha512_family<48>;

extern template class sha512_family<64>;
extern template class sha512_family<48>;

static_assert(hash<sha256>);
static_assert(hash<sha384>);
static_assert(hash<sha512>);

} // namespace vtr::crypto
