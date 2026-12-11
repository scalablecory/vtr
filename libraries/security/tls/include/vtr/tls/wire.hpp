// The TLS presentation language's wire forms (RFC 8446 3): big-endian integers of 1 to 4
// bytes and vectors behind a 1-, 2- or 3-byte length. `reader` reads with bounds checks
// (a failed read latches: every later read fails too); `writer` writes into a caller
// buffer, with nested vectors whose length is filled in when they close, and latches a
// failure when the buffer is too small or a vector's length leaves its range.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::tls {

class reader {
public:
  explicit reader(std::span<const std::byte> in) noexcept : in_(in) {}

  [[nodiscard]] bool ok() const noexcept { return ok_; }
  [[nodiscard]] bool done() const noexcept { return ok_ && at_ == in_.size(); }
  [[nodiscard]] std::size_t remaining() const noexcept { return in_.size() - at_; }
  [[nodiscard]] std::size_t position() const noexcept { return at_; }

  std::uint32_t integer(std::size_t bytes) noexcept {
    if (!ok_ || remaining() < bytes) {
      ok_ = false;
      return 0;
    }
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < bytes; ++i)
      v = (v << 8) | std::uint32_t(in_[at_ + i]);
    at_ += bytes;
    return v;
  }
  std::uint8_t u8() noexcept { return static_cast<std::uint8_t>(integer(1)); }
  std::uint16_t u16() noexcept { return static_cast<std::uint16_t>(integer(2)); }
  std::uint32_t u24() noexcept { return integer(3); }
  std::uint32_t u32() noexcept { return integer(4); }

  std::span<const std::byte> bytes(std::size_t n) noexcept {
    if (!ok_ || remaining() < n) {
      ok_ = false;
      return {};
    }
    const auto s = in_.subspan(at_, n);
    at_ += n;
    return s;
  }

  // A vector behind a `prefix`-byte length, which must lie in [min, max].
  std::span<const std::byte> vector(std::size_t prefix, std::size_t min, std::size_t max) noexcept {
    const std::size_t n = integer(prefix);
    if (!ok_ || n < min || n > max) {
      ok_ = false;
      return {};
    }
    return bytes(n);
  }

  void fail() noexcept { ok_ = false; }

private:
  std::span<const std::byte> in_;
  std::size_t at_ = 0;
  bool ok_ = true;
};

class writer {
public:
  explicit writer(std::span<std::byte> out) noexcept : out_(out) {}

  [[nodiscard]] bool ok() const noexcept { return ok_; }
  [[nodiscard]] std::size_t size() const noexcept { return at_; }
  [[nodiscard]] std::span<std::byte> written() const noexcept { return out_.first(at_); }

  void integer(std::uint32_t v, std::size_t bytes) noexcept {
    if (!ok_ || out_.size() - at_ < bytes) {
      ok_ = false;
      return;
    }
    for (std::size_t i = 0; i < bytes; ++i)
      out_[at_ + i] = static_cast<std::byte>(v >> (8 * (bytes - 1 - i)));
    at_ += bytes;
  }
  void u8(std::uint8_t v) noexcept { integer(v, 1); }
  void u16(std::uint16_t v) noexcept { integer(v, 2); }
  void u24(std::uint32_t v) noexcept { integer(v, 3); }
  void u32(std::uint32_t v) noexcept { integer(v, 4); }
  void bytes(std::span<const std::byte> b) noexcept {
    if (!ok_ || out_.size() - at_ < b.size()) {
      ok_ = false;
      return;
    }
    for (std::size_t i = 0; i < b.size(); ++i)
      out_[at_ + i] = b[i];
    at_ += b.size();
  }
  // Marks the output invalid (a caller-side inconsistency, as a random not 32 bytes).
  void fail() noexcept { ok_ = false; }

  // A whole vector: its `prefix`-byte length (in [min, max]) and its bytes.
  void vector(std::size_t prefix, std::span<const std::byte> b, std::size_t min,
              std::size_t max) noexcept {
    if (b.size() < min || b.size() > max) {
      ok_ = false;
      return;
    }
    integer(static_cast<std::uint32_t>(b.size()), prefix);
    bytes(b);
  }

  // A vector written piece by piece: open() reserves the length, close() fills it in.
  struct mark {
    std::size_t at;
    std::size_t prefix;
  };
  [[nodiscard]] mark open(std::size_t prefix) noexcept {
    const mark m{at_, prefix};
    integer(0, prefix);
    return m;
  }
  void close(mark m, std::size_t min, std::size_t max) noexcept {
    if (!ok_)
      return;
    const std::size_t n = at_ - m.at - m.prefix;
    if (n < min || n > max) {
      ok_ = false;
      return;
    }
    for (std::size_t i = 0; i < m.prefix; ++i)
      out_[m.at + i] = static_cast<std::byte>(n >> (8 * (m.prefix - 1 - i)));
  }

private:
  std::span<std::byte> out_;
  std::size_t at_ = 0;
  bool ok_ = true;
};

} // namespace vtr::tls
