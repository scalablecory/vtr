// What a page writes into its response (page.hpp): literals, numbers, and texts escaped for
// HTML or for an address.
#include <vtr/core/panic.hpp>
#include <vtr/web/page.hpp>

namespace vtr::web {

namespace {

// The characters that are escaped between tags and in quotes, all below 64.
constexpr std::uint64_t escaped = std::uint64_t{1} << '&' | std::uint64_t{1} << '<' |
                                  std::uint64_t{1} << '>' | std::uint64_t{1} << '"' |
                                  std::uint64_t{1} << '\'';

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

page::page(http::response& answer) noexcept : answer_(&answer) {
  if (answer.body_size() != 0)
    vtr::panic("web::page: the response has a body already");
}

void page::finish() const noexcept {
  if (answer_ == nullptr)
    vtr::panic("web::page: this page was moved away or is finished");
  http::response& answer = *std::exchange(answer_, nullptr);
  if (full_) {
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
  if (!full_ && !literal.empty() && !answer_->write(literal))
    full_ = true;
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
  for (std::size_t i = 0; i < text.size(); ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (c >= 64 || ((escaped >> c) & 1) == 0)
      continue;
    put(text.substr(from, i - from));
    put(reference_of(text[i]));
    from = i + 1;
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

} // namespace vtr::web
