// QUIC variable-length integers (RFC 9000 16) and the bounded reader and writer every
// codec in the library uses. A reader never reads past its span; a writer never writes
// past its span and remembers that it ran out (`ok()`), so a codec checks once at the end.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::quic {

inline constexpr std::uint64_t max_varint = (std::uint64_t{1} << 62) - 1;

// The shortest encoding of `v` (1, 2, 4 or 8 bytes); 0 when v is over 2^62 - 1.
constexpr std::size_t varint_size(std::uint64_t v) noexcept {
  if (v < 64)
    return 1;
  if (v < 16384)
    return 2;
  if (v < (std::uint64_t{1} << 30))
    return 4;
  if (v <= max_varint)
    return 8;
  return 0;
}

class reader {
public:
  constexpr reader() noexcept = default;
  constexpr explicit reader(std::span<const std::byte> s) noexcept : s_(s) {}

  [[nodiscard]] constexpr std::size_t position() const noexcept { return pos_; }
  [[nodiscard]] constexpr std::size_t remaining() const noexcept { return s_.size() - pos_; }
  [[nodiscard]] constexpr bool empty() const noexcept { return pos_ == s_.size(); }
  [[nodiscard]] constexpr std::span<const std::byte> rest() const noexcept {
    return s_.subspan(pos_);
  }

  [[nodiscard]] constexpr bool u8(std::uint8_t& v) noexcept {
    if (pos_ >= s_.size())
      return false;
    v = static_cast<std::uint8_t>(s_[pos_++]);
    return true;
  }
  // A big-endian integer of `n` bytes (n at most 8).
  [[nodiscard]] constexpr bool uint(std::size_t n, std::uint64_t& v) noexcept {
    if (remaining() < n)
      return false;
    v = 0;
    for (std::size_t i = 0; i < n; ++i)
      v = (v << 8) | static_cast<std::uint8_t>(s_[pos_++]);
    return true;
  }
  // A variable-length integer; `len` receives its encoded length when given.
  [[nodiscard]] constexpr bool varint(std::uint64_t& v, std::size_t* len = nullptr) noexcept {
    if (pos_ >= s_.size())
      return false;
    const std::size_t n = std::size_t{1} << (static_cast<std::uint8_t>(s_[pos_]) >> 6);
    if (remaining() < n)
      return false;
    v = static_cast<std::uint8_t>(s_[pos_]) & 0x3f;
    for (std::size_t i = 1; i < n; ++i)
      v = (v << 8) | static_cast<std::uint8_t>(s_[pos_ + i]);
    pos_ += n;
    if (len)
      *len = n;
    return true;
  }
  [[nodiscard]] constexpr bool bytes(std::size_t n, std::span<const std::byte>& out) noexcept {
    if (remaining() < n)
      return false;
    out = s_.subspan(pos_, n);
    pos_ += n;
    return true;
  }
  [[nodiscard]] constexpr bool skip(std::size_t n) noexcept {
    if (remaining() < n)
      return false;
    pos_ += n;
    return true;
  }

private:
  std::span<const std::byte> s_{};
  std::size_t pos_ = 0;
};

class writer {
public:
  constexpr writer() noexcept = default;
  constexpr explicit writer(std::span<std::byte> s) noexcept : s_(s) {}

  [[nodiscard]] constexpr std::size_t size() const noexcept { return n_; }
  [[nodiscard]] constexpr std::size_t remaining() const noexcept { return s_.size() - n_; }
  [[nodiscard]] constexpr bool ok() const noexcept { return ok_; }
  [[nodiscard]] constexpr std::span<std::byte> written() const noexcept {
    return s_.first(n_);
  }
  [[nodiscard]] constexpr std::byte* cursor() const noexcept { return s_.data() + n_; }

  constexpr void u8(std::uint8_t v) noexcept {
    if (n_ >= s_.size()) {
      ok_ = false;
      return;
    }
    s_[n_++] = static_cast<std::byte>(v);
  }
  constexpr void uint(std::uint64_t v, std::size_t n) noexcept {
    if (remaining() < n) {
      ok_ = false;
      return;
    }
    for (std::size_t i = 0; i < n; ++i)
      s_[n_ + i] = static_cast<std::byte>(v >> (8 * (n - 1 - i)));
    n_ += n;
  }
  // `v` in exactly `n` bytes (1, 2, 4 or 8), when it fits; the shortest form when n is 0.
  constexpr void varint(std::uint64_t v, std::size_t n = 0) noexcept {
    const std::size_t min = varint_size(v);
    if (n == 0)
      n = min;
    if (min == 0 || n < min || (n != 1 && n != 2 && n != 4 && n != 8) || remaining() < n) {
      ok_ = false;
      return;
    }
    const std::uint8_t prefix = n == 1 ? 0x00 : n == 2 ? 0x40 : n == 4 ? 0x80 : 0xc0;
    uint(v, n);
    s_[n_ - n] |= static_cast<std::byte>(prefix);
  }
  constexpr void bytes(std::span<const std::byte> b) noexcept {
    if (remaining() < b.size()) {
      ok_ = false;
      return;
    }
    for (std::size_t i = 0; i < b.size(); ++i)
      s_[n_ + i] = b[i];
    n_ += b.size();
  }
  constexpr void zeros(std::size_t k) noexcept {
    if (remaining() < k) {
      ok_ = false;
      return;
    }
    for (std::size_t i = 0; i < k; ++i)
      s_[n_ + i] = std::byte{0};
    n_ += k;
  }
  // Back to `n` bytes written, clearing a failure (undoes a frame that did not fit).
  constexpr void rollback(std::size_t n) noexcept {
    n_ = n < n_ ? n : n_;
    ok_ = true;
  }
  // Reserves `k` bytes to fill in later; returns where they start.
  constexpr std::byte* reserve(std::size_t k) noexcept {
    if (remaining() < k) {
      ok_ = false;
      return nullptr;
    }
    std::byte* p = s_.data() + n_;
    n_ += k;
    return p;
  }

private:
  std::span<std::byte> s_{};
  std::size_t n_ = 0;
  bool ok_ = true;
};

// Writes `v` into exactly `n` bytes at `p` (for a length reserved earlier).
constexpr void put_varint_at(std::byte* p, std::uint64_t v, std::size_t n) noexcept {
  writer w(std::span<std::byte>(p, n));
  w.varint(v, n);
}

} // namespace vtr::quic
