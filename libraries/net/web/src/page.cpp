// What a page writes into its response (page.hpp): literals, numbers, and texts escaped for
// HTML or for an address.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/web/page.hpp>

namespace vtr::web {

namespace {

// The characters that are escaped between tags and in quotes, all below 64.
constexpr std::uint64_t escaped = std::uint64_t{1} << '&' | std::uint64_t{1} << '<' |
                                  std::uint64_t{1} << '>' | std::uint64_t{1} << '"' |
                                  std::uint64_t{1} << '\'' | std::uint64_t{1} << '\r';
// Without a branch on the character: a text's letters and spaces cannot be foretold.
constexpr bool is_escaped(char c) noexcept {
  const auto byte = static_cast<unsigned char>(c);
  return ((escaped >> (byte & 63)) & std::uint64_t{byte < 64}) != 0;
}

// Whether none of eight characters is escaped: is a byte zero once it is compared with each?
// `&` and `'` differ in their lowest bit alone, `<` and `>` in the next.
bool none_escaped(const char* eight) noexcept {
  constexpr std::uint64_t each = 0x0101010101010101;
  std::uint64_t word;
  __builtin_memcpy(&word, eight, sizeof word);
  const auto zeros = [](std::uint64_t bytes) { return (bytes - each) & ~bytes; };
  const std::uint64_t found = zeros((word | each) ^ each * '\'') |
                              zeros((word | each * 2) ^ each * '>') | zeros(word ^ each * '"') |
                              zeros(word ^ each * '\r');
  return (found & each * 0x80) == 0;
}

constexpr std::string_view reference_of(char c) noexcept {
  switch (c) {
  case '&':
    return "&amp;";
  case '<':
    return "&lt;";
  case '>':
    return "&gt;";
  case '"':
    return "&quot;";
  case '\r': // of which a browser makes a '\n'
    return "&#13;";
  default:
    return "&#39;";
  }
}

// RFC 3986 2.3.
constexpr bool is_unreserved(char c) noexcept {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
         c == '.' || c == '_' || c == '~';
}

} // namespace

void page::finish() const noexcept {
  if (answer_ == nullptr)
    vtr::panic("web::page: this page was moved away or is finished");
  http::response& answer = *std::exchange(answer_, nullptr);
  // Another page that began since, and was dropped or not, has written over this one.
  if (full_ || answer.body_turn() != turn_) {
    answer.clear_body();
    answer.status = 500;
  } else {
    answer.content_type = "text/html; charset=utf-8";
  }
}

void page::put(std::string_view literal) noexcept {
  if (answer_ == nullptr)
    vtr::panic("web::page: this page was moved away or is finished");
  // An empty text may have no address, which the copy of a write does not take.
  if (full_ || literal.empty())
    return;
  wrote_ = true;
  full_ = !is_in_answer() || !answer_->write(literal);
}

void page::put_number(std::string_view before, bool negative, std::uint64_t magnitude) noexcept {
  put(before);
  if (negative)
    put("-");
  const auto digits = charconv::digits(magnitude);
  put(digits);
}

void page::put_escaped(std::string_view before, std::string_view text) noexcept {
  put(before);
  std::size_t from = 0;
  for (std::size_t i = 0; i < text.size();) {
    if (text.size() - i >= 8 && none_escaped(text.data() + i)) {
      i += 8;
      continue;
    }
    for (const std::size_t end = i + std::min<std::size_t>(8, text.size() - i); i < end; ++i) {
      if (!is_escaped(text[i])) [[likely]]
        continue;
      put(text.substr(from, i - from));
      put(reference_of(text[i]));
      from = i + 1;
    }
  }
  put(text.substr(from));
}

void page::put_word(std::string_view before, std::string_view text) noexcept {
  put(before);
  std::size_t from = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (is_unreserved(text[i]))
      continue;
    const auto byte = static_cast<unsigned char>(text[i]);
    const char escape[] = {'%', "0123456789ABCDEF"[byte >> 4], "0123456789ABCDEF"[byte & 15]};
    put(text.substr(from, i - from));
    put({escape, sizeof escape});
    from = i + 1;
  }
  put(text.substr(from));
}

void page::put_segment(std::string_view before, std::string_view text) noexcept {
  // An empty one could make "//", behind which a site stands, and `..` is the folder above,
  // however it is escaped. A `.` is the folder itself.
  put_word(before, text.empty() || text == ".." ? "." : text);
}

void page::put_mailbox(std::string_view before, std::string_view text,
                       bool may_have_site) noexcept {
  // `?` and `&` begin a subject or a copy, a comma or a `;` another mailbox, for a mail program
  // that has undone the %.. .
  const std::size_t at = text.find('@');
  if (text.find_first_of("?&,;<>\r\n") != std::string_view::npos ||
      (at != std::string_view::npos &&
       (!may_have_site || text.find('@', at + 1) != std::string_view::npos))) {
    put(before);
    return;
  }
  put_word(before, text.substr(0, at));
  if (at != std::string_view::npos)
    put_word("@", text.substr(at + 1));
}

void page::put_phone(std::string_view before, std::string_view text) noexcept {
  put(before);
  // `*` and `#` are orders to a phone. Another character is no number, or not that number alone.
  if (text.find_first_not_of("0123456789+-(). ") != std::string_view::npos)
    return;
  for (std::size_t from = 0; from < text.size();) {
    const std::size_t space = std::min(text.find(' ', from), text.size());
    put(text.substr(from, space - from));
    from = space + 1;
  }
}

void page::put_paint(std::string_view before, std::string_view text) noexcept {
  for (std::size_t at = text.find('('); at != std::string_view::npos; at = text.find('(', at + 1))
    if (!detail::is_color_function(text.substr(0, at)))
      text = "none";
  put_escaped(before, text);
}

} // namespace vtr::web
