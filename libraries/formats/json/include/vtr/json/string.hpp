// JSON string contents (RFC 8259 7): decoding escapes, and comparing raw contents with a
// decoded string without decoding them anywhere.
//
// "Raw" contents are the bytes between a string's quotes as the reader hands them out
// (`reader::text()`): escapes undecoded, UTF-8 already validated. These functions decode
// the escapes (`\"`, `\\`, `\/`, `\b`, `\f`, `\n`, `\r`, `\t`, `\uXXXX`, and a UTF-16
// surrogate pair as two `\u` escapes) and copy every other byte as it is. Decoding never
// lengthens: a buffer of `raw.size()` bytes always suffices.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/json/detail/utf8.hpp>
#include <vtr/json/error.hpp>

namespace vtr::json {
namespace detail {

constexpr int hex_value(char c) noexcept {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

// The four hex digits at `p`.
constexpr std::expected<std::uint32_t, error> hex4(const char* p, const char* end) noexcept {
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i) {
    if (p + i >= end)
      return std::unexpected(error::unexpected_end);
    const int digit = hex_value(p[i]);
    if (digit < 0)
      return std::unexpected(error::invalid_escape);
    v = v * 16 + static_cast<std::uint32_t>(digit);
  }
  return v;
}

// One escape: the scalar value it stands for and how many bytes of text it takes.
struct escape {
  std::uint32_t code_point = 0;
  std::size_t length = 0;
};

// The escape at `p` (where `*p == '\\'`), the text ending at `end`. A high surrogate must
// be followed at once by an escaped low one (RFC 8259 7 and 8.2); anything else around a
// surrogate is `unpaired_surrogate`.
constexpr std::expected<escape, error> parse_escape(const char* p, const char* end) noexcept {
  if (end - p < 2)
    return std::unexpected(error::unexpected_end);
  switch (p[1]) {
  case '"':
  case '\\':
  case '/':
    return escape{static_cast<std::uint32_t>(p[1]), 2};
  case 'b':
    return escape{'\b', 2};
  case 'f':
    return escape{'\f', 2};
  case 'n':
    return escape{'\n', 2};
  case 'r':
    return escape{'\r', 2};
  case 't':
    return escape{'\t', 2};
  case 'u':
    break;
  default:
    return std::unexpected(error::invalid_escape);
  }
  const auto high = hex4(p + 2, end);
  if (!high.has_value())
    return std::unexpected(high.error());
  if (*high >= 0xdc00 && *high <= 0xdfff)
    return std::unexpected(error::unpaired_surrogate);
  if (*high < 0xd800 || *high > 0xdbff)
    return escape{*high, 6};
  const char* next = p + 6;
  if (next == end || (next + 1 == end && *next == '\\'))
    return std::unexpected(error::unexpected_end);
  if (next[0] != '\\' || next[1] != 'u')
    return std::unexpected(error::unpaired_surrogate);
  const auto low = hex4(next + 2, end);
  if (!low.has_value())
    return std::unexpected(low.error());
  if (*low < 0xdc00 || *low > 0xdfff)
    return std::unexpected(error::unpaired_surrogate);
  return escape{0x10000 + ((*high - 0xd800) << 10) + (*low - 0xdc00), 12};
}

} // namespace detail

// Decodes `raw` into `out`; returns the decoded string (a view of `out`).
// `error::overflow` when `out` is too small; `invalid_escape`, `unpaired_surrogate` or
// `unexpected_end` when `raw` did not come from the reader and has a bad escape.
constexpr std::expected<std::string_view, error> unescape(std::string_view raw,
                                                          std::span<char> out) noexcept {
  const char* p = raw.data();
  const char* const end = raw.data() + raw.size();
  std::size_t w = 0;
  while (p < end) {
    if (*p != '\\') {
      if (w == out.size())
        return std::unexpected(error::overflow);
      out[w++] = *p++;
      continue;
    }
    const auto e = detail::parse_escape(p, end);
    if (!e.has_value())
      return std::unexpected(e.error());
    char bytes[4] = {};
    const std::size_t n = detail::encode_utf8(e->code_point, bytes);
    if (out.size() - w < n)
      return std::unexpected(error::overflow);
    for (std::size_t i = 0; i < n; ++i)
      out[w++] = bytes[i];
    p += e->length;
  }
  return std::string_view(out.data(), w);
}

// Whether `raw`, decoded, equals `decoded` byte for byte: matches a member name against
// a known one with no buffer. A bad escape in `raw` compares unequal.
constexpr bool raw_equals(std::string_view raw, std::string_view decoded) noexcept {
  const char* p = raw.data();
  const char* const end = raw.data() + raw.size();
  std::size_t at = 0;
  while (p < end) {
    if (*p != '\\') {
      if (at == decoded.size() || decoded[at] != *p)
        return false;
      ++at;
      ++p;
      continue;
    }
    const auto e = detail::parse_escape(p, end);
    if (!e.has_value())
      return false;
    char bytes[4] = {};
    const std::size_t n = detail::encode_utf8(e->code_point, bytes);
    if (decoded.size() - at < n)
      return false;
    for (std::size_t i = 0; i < n; ++i)
      if (decoded[at + i] != bytes[i])
        return false;
    at += n;
    p += e->length;
  }
  return at == decoded.size();
}

} // namespace vtr::json
