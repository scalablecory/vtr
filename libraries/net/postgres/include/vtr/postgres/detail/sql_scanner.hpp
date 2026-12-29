// Takes a statement's text apart, as far as the checks of it need (statement_check.hpp): words,
// places, and what stands inside of texts, quoted names and comments.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vtr::postgres::detail {

constexpr char lower(char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}
constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }
constexpr bool is_word(char c) noexcept {
  return (lower(c) >= 'a' && lower(c) <= 'z') || is_digit(c) || c == '_' || c == '$' ||
         static_cast<unsigned char>(c) >= 0x80;
}
constexpr bool is_space(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

// Goes through SQL (PostgreSQL's documentation, "Lexical Structure") far enough to tell what
// stands outside of texts, quoted names and comments.
class sql_scanner {
public:
  constexpr explicit sql_scanner(std::string_view text) noexcept : text_(text) {}

  enum class part : std::uint8_t { end, word, place, semicolon, other, unfinished };
  // The next part, whose text is `found`; for a place `number` is its number.
  constexpr part next() noexcept {
    while (at_ < text_.size()) {
      const std::size_t from = at_;
      const char letter = text_[at_];
      if (is_space(letter)) {
        ++at_;
      } else if (ahead("--")) {
        skip_line();
      } else if (ahead("/*")) {
        if (!skip_comment())
          return part::unfinished;
      } else if (letter == '\'' || letter == '"') {
        if (!skip_quoted(letter, false))
          return part::unfinished;
        found = text_.substr(from, at_ - from);
        return part::other;
      } else if (letter == '$') {
        return after_dollar();
      } else if (is_digit(letter)) {
        // `1` and what hangs on it, so that a name behind it is no word of its own.
        while (at_ < text_.size() && is_word(text_[at_]))
          ++at_;
        found = text_.substr(from, at_ - from);
        return part::other;
      } else if (is_word(letter)) {
        while (at_ < text_.size() && is_word(text_[at_]))
          ++at_;
        found = text_.substr(from, at_ - from);
        // E'...' has backslashes; the other letters in front of a quote change nothing here.
        if (at_ < text_.size() && text_[at_] == '\'' && found.size() == 1) {
          const bool backslashes = lower(found[0]) == 'e';
          do {
            if (!skip_quoted('\'', backslashes))
              return part::unfinished;
          } while (backslashes && goes_on());
          return part::other;
        }
        return part::word;
      } else {
        ++at_;
        found = text_.substr(from, 1);
        return letter == ';' ? part::semicolon : part::other;
      }
    }
    return part::end;
  }

  std::string_view found;
  std::size_t number = 0;

private:
  [[nodiscard]] constexpr bool ahead(std::string_view what) const noexcept {
    return text_.substr(at_).starts_with(what);
  }
  // A comment behind `--`: either character ends its line.
  constexpr void skip_line() noexcept {
    at_ = text_.find_first_of("\n\r", at_);
    if (at_ == text_.npos)
      at_ = text_.size();
  }
  // Whether a text that has ended goes on on a later line, as the first part began: then we are
  // at its next quote.
  constexpr bool goes_on() noexcept {
    const std::size_t from = at_;
    bool next_line = false;
    while (at_ < text_.size()) {
      if (ahead("--")) {
        skip_line();
      } else if (is_space(text_[at_])) {
        next_line = next_line || text_[at_] == '\n' || text_[at_] == '\r';
        ++at_;
      } else {
        if (next_line && text_[at_] == '\'')
          return true;
        break;
      }
    }
    at_ = from;
    return false;
  }
  // Comments nest.
  constexpr bool skip_comment() noexcept {
    std::size_t deep = 0;
    while (at_ < text_.size()) {
      if (ahead("/*")) {
        ++deep;
        at_ += 2;
      } else if (ahead("*/")) {
        at_ += 2;
        if (--deep == 0)
          return true;
      } else {
        ++at_;
      }
    }
    return false;
  }
  // A quote inside is written twice, which reads here as an end and a new beginning.
  constexpr bool skip_quoted(char quote, bool backslashes) noexcept {
    ++at_;
    while (at_ < text_.size()) {
      const char c = text_[at_++];
      if (c == '\\' && backslashes)
        ++at_;
      else if (c == quote)
        return true;
    }
    return false;
  }
  // $1 is a place, $$...$$ and $tag$...$tag$ are texts.
  constexpr part after_dollar() noexcept {
    const std::size_t from = at_++;
    if (at_ < text_.size() && is_digit(text_[at_])) {
      number = 0;
      while (at_ < text_.size() && is_digit(text_[at_])) {
        number = number * 10 + static_cast<std::size_t>(text_[at_++] - '0');
        if (number > 65535)
          return part::unfinished;
      }
      found = text_.substr(from, at_ - from);
      return part::place;
    }
    while (at_ < text_.size() && text_[at_] != '$' && is_word(text_[at_]))
      ++at_;
    if (at_ == text_.size() || text_[at_] != '$') {
      found = text_.substr(from, at_ - from);
      return part::other;
    }
    const std::string_view tag = text_.substr(from, ++at_ - from);
    const std::size_t end = text_.find(tag, at_);
    if (end == text_.npos)
      return part::unfinished;
    at_ = end + tag.size();
    found = text_.substr(from, at_ - from);
    return part::other;
  }

  std::string_view text_;
  std::size_t at_ = 0;
};

constexpr bool same_word(std::string_view word, std::string_view small) noexcept {
  if (word.size() != small.size())
    return false;
  for (std::size_t i = 0; i < word.size(); ++i)
    if (lower(word[i]) != small[i])
      return false;
  return true;
}
template <std::size_t N>
constexpr bool one_of(std::string_view word, const std::string_view (&words)[N]) noexcept {
  for (const std::string_view one : words)
    if (same_word(word, one))
      return true;
  return false;
}

} // namespace vtr::postgres::detail
