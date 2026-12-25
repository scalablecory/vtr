// Percent-encoding (RFC 3986 2.1) and the form serializer (WHATWG URL standard 5.2).
#include <vtr/uri/detail/chars.hpp>
#include <vtr/uri/encode.hpp>

namespace vtr::uri {

namespace {
// Whether `c` stands for itself. The form's set is letters, digits and "*-._".
bool stays(char c, plus mode) noexcept {
  if (mode == plus::space && (c == '~' || c == '*'))
    return c == '*';
  return detail::in(c, detail::unreserved);
}
} // namespace

std::size_t encoded_size(std::string_view text, plus mode) noexcept {
  std::size_t n = 0;
  for (const char c : text)
    n += stays(c, mode) || (c == ' ' && mode == plus::space) ? 1 : 3;
  return n;
}

std::size_t encode_into(std::string_view text, std::span<char> out, plus mode) noexcept {
  static constexpr char upper_hex[] = "0123456789ABCDEF";
  std::size_t n = 0;
  for (const char c : text) {
    if (stays(c, mode)) {
      out[n++] = c;
    } else if (c == ' ' && mode == plus::space) {
      out[n++] = '+';
    } else {
      const auto byte = static_cast<unsigned char>(c);
      out[n++] = '%';
      out[n++] = upper_hex[byte >> 4];
      out[n++] = upper_hex[byte & 15];
    }
  }
  return n;
}

std::expected<std::string_view, outcome> encode(std::string_view text, alloc::arena& arena,
                                                plus mode) noexcept {
  bool as_it_is = true;
  for (const char c : text)
    as_it_is = as_it_is && stays(c, mode);
  if (as_it_is)
    return text;
  const std::size_t size = encoded_size(text, mode);
  auto* const out = static_cast<char*>(arena.allocate(size, 1));
  if (out == nullptr)
    return std::unexpected(outcome::no_room);
  (void)encode_into(text, {out, size}, mode);
  return std::string_view(out, size);
}

} // namespace vtr::uri
