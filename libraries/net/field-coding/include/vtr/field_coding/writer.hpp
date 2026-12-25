// Integers and texts written one after another into a span that nothing leaves, and read one
// after another out of one (RFC 7541 5, RFC 9204 4.1; decision 0255 items 19 to 21). All of it
// is over integer.hpp's and huffman.hpp's calls. To write with those, a program adds the sizes
// up first.
//
//   fc::writer out(room);
//   out.integer(0, 4);                          // HTTP/2: the name follows as a text
//   out.string("custom-key", {.lowercase = true});
//   out.string("custom-value");
//   send(out.written());                        // empty when `room` was too small
//
// Nothing here allocates or throws, and the writer is constexpr.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/field_coding/huffman.hpp>
#include <vtr/field_coding/integer.hpp>

namespace vtr::field_coding {

// How `writer::string` writes a text. `prefix` is how many bits of the first byte the length
// begins in, 1 to 7: 7 in HTTP/2; 7, 5 or 3 in HTTP/3, as the RFC draws each form. The bit
// above it is the text's own (packed or not), and `bits` are the ones above that.
struct string_options {
  int prefix = 7;
  int bits = 0;
  bool lowercase = false; // A to Z as a to z: names of headers have to be (RFC 9113 8.2)
  bool pack = true;       // Huffman code where it is no longer; false for the text as it is
};

// Writes prefix integers and string literals into `out`, one behind the other. Each call
// writes all of its bytes or none, and after one that did not fit, none are written any more:
// so there is never a header with a hole in it.
class writer {
public:
  explicit constexpr writer(std::span<std::byte> out) noexcept : out_(out) {}

  // `value`, 0 to 2^62 - 1, beginning in the low `prefix` bits (1 to 8) of a byte whose upper
  // bits are `bits`: 0x80 for "1xxxxxxx" with a prefix of 7. Panics for a value or a prefix
  // outside, and for `bits` that lie in the prefix: these are the program's mistakes.
  template <std::integral I>
  constexpr void integer(I value, int prefix, int bits = 0) noexcept {
    VTR_ASSERT(prefix >= 1 && prefix <= 8);
    VTR_ASSERT(bits >= 0 && bits <= 0xff && (bits & ((1 << prefix) - 1)) == 0);
    VTR_ASSERT(!std::cmp_less(value, 0) &&
               !std::cmp_greater(value, integer_limits<std::uint64_t>::max));
    const auto number = static_cast<std::uint64_t>(value);
    if (std::byte* const at = take(integer_size(number, prefix)))
      (void)encode_integer(at, number, prefix, static_cast<std::uint8_t>(bits));
  }

  // `text` as a string literal: its length, then its bytes, in Huffman code where that is no
  // longer. Panics for a prefix outside 1 to 7 and for `bits` that lie in the prefix or in the
  // bit above it.
  constexpr void string(std::string_view text, string_options how = {}) noexcept {
    VTR_ASSERT(how.prefix >= 1 && how.prefix <= 7);
    VTR_ASSERT(how.bits >= 0 && how.bits <= 0xff && (how.bits & ((2 << how.prefix) - 1)) == 0);
    const std::size_t packed = huffman_size(text, how.lowercase);
    const bool pack = how.pack && packed <= text.size();
    const std::uint64_t length = pack ? packed : text.size();
    const std::size_t head = integer_size(length, how.prefix);
    std::byte* at = take(head + static_cast<std::size_t>(length));
    if (at == nullptr)
      return;
    const int first = how.bits | (pack ? 1 << how.prefix : 0);
    at += encode_integer(at, length, how.prefix, static_cast<std::uint8_t>(first));
    if (pack) {
      (void)huffman_encode(text, at, how.lowercase);
      return;
    }
    for (const char c : text)
      *at++ = static_cast<std::byte>(how.lowercase ? lower(c) : c);
  }

  // Whether everything fitted.
  [[nodiscard]] constexpr bool fits() const noexcept { return needed_ <= out_.size(); }
  // What was written; empty when something did not fit.
  [[nodiscard]] constexpr std::span<const std::byte> written() const noexcept {
    return fits() ? out_.first(needed_) : std::span<std::byte>();
  }
  // The bytes that all calls together take, also when they did not fit: the size for a second
  // try.
  [[nodiscard]] constexpr std::size_t needed() const noexcept { return needed_; }

private:
  // Room for `size` bytes, or nullptr. `needed_` only grows, so nothing fits after a miss.
  constexpr std::byte* take(std::size_t size) noexcept {
    const std::size_t from = needed_;
    needed_ += size;
    return fits() ? out_.data() + from : nullptr;
  }

  std::span<std::byte> out_;
  std::size_t needed_ = 0; // bytes of all calls so far, written or not
};

// Why `read_text` gave no text.
enum class text_error : std::uint8_t {
  broken,   // no string literal is there, or it ends too early, or its Huffman code is wrong
  too_long, // the text is whole and longer than the room for it
};

// A static English description.
[[nodiscard]] constexpr const char* describe(text_error why) noexcept {
  return why == text_error::too_long ? "a text that is longer than the room for it"
                                     : "not a whole text";
}

// A static English description of what the calls of integer.hpp and huffman.hpp answer.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::truncated:
    return "the bytes end inside a number or a text";
  case error::integer_overflow:
    return "a number that is too large or too long";
  case error::huffman:
    break;
  }
  return "a text whose Huffman code is wrong";
}

// Reads the integer at `in[out_at]`, which begins in the low `prefix` bits (1 to 8), and moves
// `out_at` behind it; the bits above the prefix are the caller's to look at. An error leaves
// `out_at`: `truncated`, also when `out_at` is the end of `in`, or `integer_overflow` past the
// limits of `U`: std::uint32_t for HTTP/2, std::uint64_t for HTTP/3. Panics for another prefix.
template <integer_width U = std::uint32_t>
[[nodiscard]] constexpr std::expected<U, error>
read_integer(std::span<const std::byte> in, std::size_t& out_at, int prefix) noexcept {
  VTR_ASSERT(prefix >= 1 && prefix <= 8);
  if (out_at >= in.size())
    return std::unexpected(error::truncated);
  const auto number = decode_integer<U>(in.subspan(out_at), prefix);
  if (!number)
    return std::unexpected(number.error());
  out_at += number->used;
  return number->value;
}

// Reads the string literal at `in[out_at]`, whose length begins in the low `prefix` bits (1 to
// 7, and it panics for another), into `room`, and moves `out_at` behind it. The result is in
// `room`, as `writer::string` was given it, and any byte may be in it: it comes from the other
// side. text_error::too_long moves `out_at` too, so that the next text can be read;
// text_error::broken leaves it, and what is in `room` after either is of no use.
[[nodiscard]] inline std::expected<std::string_view, text_error>
read_text(std::span<const std::byte> in, std::size_t& out_at, std::span<char> room,
          int prefix = 7) noexcept {
  VTR_ASSERT(prefix >= 1 && prefix <= 7);
  std::size_t at = out_at;
  const auto length = read_integer(in, at, prefix);
  if (!length || *length > in.size() - at)
    return std::unexpected(text_error::broken);
  const bool packed = (std::to_integer<unsigned>(in[out_at]) & (1u << prefix)) != 0;
  const auto size = decode_string({in.subspan(at, *length), packed}, room);
  if (!size)
    return std::unexpected(text_error::broken);
  out_at = at + *length;
  if (*size > room.size())
    return std::unexpected(text_error::too_long);
  return std::string_view(room.data(), *size);
}

} // namespace vtr::field_coding
