// Bounded little-endian readers and writers for payload codecs. A read past the end or
// a write past the buffer sets the cursor's failure and touches nothing; callers check
// once at the end.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/core/endian.hpp>

namespace vtr::hatproto::detail {

class reader {
public:
  constexpr explicit reader(std::span<const std::byte> in) noexcept : in_(in) {}

  constexpr std::size_t remaining() const noexcept { return failed_ ? 0 : in_.size() - pos_; }
  constexpr bool failed() const noexcept { return failed_; }
  constexpr bool at_end() const noexcept { return !failed_ && pos_ == in_.size(); }

  constexpr std::uint8_t u8() noexcept {
    const std::byte* p = take(1);
    return p != nullptr ? std::to_integer<std::uint8_t>(*p) : 0;
  }
  constexpr std::uint16_t u16() noexcept {
    const std::byte* p = take(2);
    return p != nullptr ? load_le16(p) : 0;
  }
  constexpr std::uint32_t u32() noexcept {
    const std::byte* p = take(4);
    return p != nullptr ? load_le32(p) : 0;
  }
  constexpr std::uint64_t u64() noexcept {
    const std::byte* p = take(8);
    return p != nullptr ? load_le64(p) : 0;
  }
  constexpr std::int32_t i32() noexcept { return static_cast<std::int32_t>(u32()); }
  constexpr std::int64_t i64() noexcept { return static_cast<std::int64_t>(u64()); }
  constexpr double f64() noexcept { return std::bit_cast<double>(u64()); }
  // A view of the next n bytes (empty, and the cursor failed, if fewer remain).
  constexpr std::span<const std::byte> bytes(std::size_t n) noexcept {
    const std::byte* p = take(n);
    return p != nullptr ? std::span<const std::byte>(p, n) : std::span<const std::byte>{};
  }

private:
  constexpr const std::byte* take(std::size_t n) noexcept {
    if (failed_ || in_.size() - pos_ < n) {
      failed_ = true;
      return nullptr;
    }
    const std::byte* p = in_.data() + pos_;
    pos_ += n;
    return p;
  }

  std::span<const std::byte> in_;
  std::size_t pos_ = 0;
  bool failed_ = false;
};

class writer {
public:
  constexpr explicit writer(std::span<std::byte> out) noexcept : out_(out) {}

  constexpr std::size_t size() const noexcept { return pos_; }
  constexpr bool failed() const noexcept { return failed_; }

  constexpr void u8(std::uint8_t v) noexcept {
    if (std::byte* p = take(1))
      *p = static_cast<std::byte>(v);
  }
  constexpr void u16(std::uint16_t v) noexcept {
    if (std::byte* p = take(2))
      store_le16(p, v);
  }
  constexpr void u32(std::uint32_t v) noexcept {
    if (std::byte* p = take(4))
      store_le32(p, v);
  }
  constexpr void u64(std::uint64_t v) noexcept {
    if (std::byte* p = take(8))
      store_le64(p, v);
  }
  constexpr void i32(std::int32_t v) noexcept { u32(static_cast<std::uint32_t>(v)); }
  constexpr void i64(std::int64_t v) noexcept { u64(static_cast<std::uint64_t>(v)); }
  constexpr void f64(double v) noexcept { u64(std::bit_cast<std::uint64_t>(v)); }
  void bytes(std::span<const std::byte> b) noexcept {
    if (std::byte* p = take(b.size()); p != nullptr && !b.empty())
      std::memmove(p, b.data(), b.size());
  }

private:
  constexpr std::byte* take(std::size_t n) noexcept {
    if (failed_ || out_.size() - pos_ < n) {
      failed_ = true;
      return nullptr;
    }
    std::byte* p = out_.data() + pos_;
    pos_ += n;
    return p;
  }

  std::span<std::byte> out_;
  std::size_t pos_ = 0;
  bool failed_ = false;
};

// A double that is a number: not an infinity or a NaN.
constexpr bool finite(double v) noexcept {
  return (std::bit_cast<std::uint64_t>(v) & 0x7FF0000000000000ull) != 0x7FF0000000000000ull;
}

} // namespace vtr::hatproto::detail
