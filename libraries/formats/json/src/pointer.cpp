// `format_pointer`: a reader's path as an RFC 6901 JSON Pointer (pointer.hpp).
#include <vtr/json/pointer.hpp>
#include <vtr/json/string.hpp>

namespace vtr::json {
namespace {

// Appends bytes to a bounded buffer; remembers that one did not fit.
struct appender {
  std::span<char> out;
  std::size_t used = 0;
  bool full = false;

  void put(char c) noexcept {
    if (used == out.size()) {
      full = true;
      return;
    }
    out[used++] = c;
  }
  // `c`, escaped as RFC 6901 3 says for a reference token.
  void put_token_char(char c) noexcept {
    if (c == '~') {
      put('~');
      put('0');
    } else if (c == '/') {
      put('~');
      put('1');
    } else {
      put(c);
    }
  }
};

void put_index(appender& a, std::size_t index) noexcept {
  char reversed[20];
  int n = 0;
  do {
    reversed[n++] = static_cast<char>('0' + index % 10);
    index /= 10;
  } while (index > 0);
  while (n > 0)
    a.put(reversed[--n]);
}

// A raw member name, its escapes decoded (the reader validated them).
void put_key(appender& a, std::string_view raw) noexcept {
  const char* p = raw.data();
  const char* const end = raw.data() + raw.size();
  while (p < end) {
    if (*p != '\\') {
      a.put_token_char(*p++);
      continue;
    }
    const auto e = detail::parse_escape(p, end);
    if (!e.has_value()) { // not from the reader: write the rest as it is
      while (p < end)
        a.put_token_char(*p++);
      return;
    }
    char bytes[4] = {};
    const std::size_t n = detail::encode_utf8(e->code_point, bytes);
    for (std::size_t i = 0; i < n; ++i)
      a.put_token_char(bytes[i]);
    p += e->length;
  }
}

} // namespace

std::expected<std::string_view, error> format_pointer(std::span<const path_element> path,
                                                      std::span<char> out) noexcept {
  appender a{out};
  for (const path_element& step : path) {
    a.put('/');
    if (step.is_index())
      put_index(a, step.index);
    else
      put_key(a, step.key);
  }
  if (a.full)
    return std::unexpected(error::overflow);
  return std::string_view(out.data(), a.used);
}

} // namespace vtr::json
