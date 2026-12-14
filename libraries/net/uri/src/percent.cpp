// Percent-decoding (RFC 3986 2.1): validation and sizing in one pass, then decoding.
#include <vtr/uri/percent.hpp>

namespace vtr::uri {

namespace {
// The byte an escape at `text[i]` ('%' already seen) stands for, or -1 when it is invalid.
int escape_at(std::string_view text, std::size_t i) noexcept {
  if (text.size() - i < 3)
    return -1;
  const int hi = detail::hex_value(text[i + 1]), lo = detail::hex_value(text[i + 2]);
  return hi < 0 || lo < 0 ? -1 : hi * 16 + lo;
}
} // namespace

std::optional<std::size_t> decoded_size(std::string_view text) noexcept {
  std::size_t n = 0;
  for (std::size_t i = 0; i < text.size(); ++i, ++n) {
    if (text[i] != '%')
      continue;
    if (escape_at(text, i) < 0)
      return std::nullopt;
    i += 2;
  }
  return n;
}

std::optional<std::size_t> decode_into(std::string_view text, std::span<char> out,
                                       plus mode) noexcept {
  std::size_t n = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    char c = text[i];
    if (c == '%') {
      const int v = escape_at(text, i);
      if (v < 0)
        return std::nullopt;
      c = static_cast<char>(v);
      i += 2;
    } else if (c == '+' && mode == plus::space) {
      c = ' ';
    }
    out[n++] = c;
  }
  return n;
}

std::expected<std::string_view, outcome> decode(std::string_view text, alloc::arena_ref arena,
                                                plus mode) noexcept {
  const bool plus_decodes = mode == plus::space && text.find('+') != std::string_view::npos;
  if (text.find('%') == std::string_view::npos && !plus_decodes)
    return text; // nothing to decode: borrowed, no allocation
  const auto size = decoded_size(text);
  if (!size)
    return std::unexpected(outcome::invalid_escape);
  auto* out = static_cast<char*>(arena.allocate(*size, 1));
  if (out == nullptr)
    return std::unexpected(outcome::no_room);
  (void)decode_into(text, {out, *size}, mode); // valid: decoded_size checked every escape
  return std::string_view(out, *size);
}

bool decodes_to(std::string_view raw, std::string_view text, plus mode, escapes which) noexcept {
  std::size_t j = 0;
  for (std::size_t i = 0; i < raw.size(); ++i, ++j) {
    char c = raw[i];
    if (c == '%') {
      const int v = escape_at(raw, i);
      if (v < 0)
        return false;
      c = static_cast<char>(v);
      if (which == escapes::unreserved && !detail::in(c, detail::unreserved))
        return false;
      i += 2;
    } else if (c == '+' && mode == plus::space) {
      c = ' ';
    }
    if (j == text.size() || text[j] != c)
      return false;
  }
  return j == text.size();
}

} // namespace vtr::uri
