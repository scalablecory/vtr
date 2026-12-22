// Prefix integers (RFC 7541 5.1), as HPACK and QPACK (RFC 9204 4.1.1) write them: a value
// in the low N bits of a first octet, or all ones there and the rest in 7-bit groups,
// least significant first, each but the last with its high bit set. constexpr, so an
// encoder can run at compile time (prepared field sections). No allocation.
//
// Width: `std::uint32_t` (HPACK: at most 5 octets after the prefix, a value up to 2^32 - 1)
// or `std::uint64_t` (QPACK: at most 9 octets, a value up to 2^62 - 1, which RFC 9204 4.1.1
// requires a decoder to accept). A longer or larger integer is `integer_overflow`.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <type_traits>

namespace vtr::field_coding {

// Why a representation could not be read. Input a peer sends: values, never thrown.
enum class error : std::uint8_t {
  truncated,        // the input ends inside an integer or a string literal
  integer_overflow, // an integer past its width's limit or longer than its octet limit
  huffman,          // EOS inside a string, padding over 7 bits or not EOS's leading ones
};

// The limits of one integer width (see the top of this file).
template <class U>
struct integer_limits;
// HPACK's width: 32 bits.
template <>
struct integer_limits<std::uint32_t> {
  static constexpr std::uint64_t max = 0xffffffffu;
  static constexpr std::size_t continuation_octets = 5;
};
// QPACK's width: 62 bits.
template <>
struct integer_limits<std::uint64_t> {
  static constexpr std::uint64_t max = (std::uint64_t{1} << 62) - 1;
  static constexpr std::size_t continuation_octets = 9;
};

// One of the two widths (a literal needs its `u`: an `int` is neither).
template <class U>
concept integer_width = std::is_same_v<U, std::uint32_t> || std::is_same_v<U, std::uint64_t>;

// Octets `value` takes with an N-bit prefix (1 to 8 bits).
template <integer_width U>
constexpr std::size_t integer_size(U value, int prefix) noexcept {
  U v = value;
  const U max = static_cast<U>((1u << prefix) - 1);
  if (v < max)
    return 1;
  std::size_t n = 1;
  v -= max;
  while (v >= 128) {
    v >>= 7;
    ++n;
  }
  return n + 1;
}

// Writes `value` with an N-bit prefix; `high` holds the representation's bits above the
// prefix. `out` must hold integer_size(value, prefix) octets.
template <integer_width U>
constexpr std::size_t encode_integer(std::byte* out, U value, int prefix,
                                     std::uint8_t high) noexcept {
  U v = value;
  const U max = static_cast<U>((1u << prefix) - 1);
  if (v < max) {
    out[0] = static_cast<std::byte>(high | v);
    return 1;
  }
  out[0] = static_cast<std::byte>(high | max);
  std::size_t n = 1;
  v -= max;
  while (v >= 128) {
    out[n++] = static_cast<std::byte>((v & 0x7f) | 0x80);
    v >>= 7;
  }
  out[n++] = static_cast<std::byte>(v);
  return n;
}

// A decoded integer and the octets it took.
template <integer_width U = std::uint32_t>
struct integer {
  U value;
  std::size_t used; // octets
};

// Reads an integer with an N-bit prefix from the start of `in` (the bits above the prefix
// are the caller's). `truncated` when `in` ends inside it, `integer_overflow` past the
// width's limits.
template <integer_width U = std::uint32_t>
constexpr std::expected<integer<U>, error> decode_integer(std::span<const std::byte> in,
                                                          int prefix) noexcept {
  using limits = integer_limits<U>;
  if (in.empty())
    return std::unexpected(error::truncated);
  const std::uint32_t max = (1u << prefix) - 1;
  std::uint64_t v = static_cast<std::uint32_t>(in[0]) & max;
  if (v < max)
    return integer<U>{static_cast<U>(v), 1};
  for (std::size_t i = 1, shift = 0;; ++i, shift += 7) {
    if (i >= in.size())
      return std::unexpected(error::truncated);
    if (i > limits::continuation_octets)
      return std::unexpected(error::integer_overflow);
    const auto b = static_cast<std::uint32_t>(in[i]);
    v += static_cast<std::uint64_t>(b & 0x7f) << shift;
    if (v > limits::max)
      return std::unexpected(error::integer_overflow);
    if ((b & 0x80) == 0)
      return integer<U>{static_cast<U>(v), i + 1};
  }
}

} // namespace vtr::field_coding
