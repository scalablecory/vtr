// A statement: a text that the compiler reads, as it reads std::format's.
//
//   shop.one<product>("select id, name from products where id = $1", id);
//
// What does not compile, each with a sentence:
//   - another number of values than the text has places for ($1, $2, ...);
//   - a text that was put together while the program runs, since that is how a stranger's words
//     become a part of the statement. Values stand behind it, as `id` does here. For a program
//     that has to build its statements there is `made_at_run_time`;
//   - more than one statement in a text;
//   - a word that changes the connection and not the data: `begin`, `commit`, `set`, `listen`
//     and their like. The connection is shared, so it would fall on whoever comes next.
//
// The text of a literal stays for as long as the program runs, so a statement is a pointer to
// it, and its hash is worked out by the compiler.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <vtr/core/panic.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::postgres {

// Where a statement is going to run: a word can be right in one of them alone.
enum class runs_in : std::uint8_t { shared_connection, transaction };

namespace detail {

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
        at_ = text_.find('\n', at_);
        if (at_ == text_.npos)
          at_ = text_.size();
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
          if (!skip_quoted('\'', lower(found[0]) == 'e'))
            return part::unfinished;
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

// What is wrong with a text, or null; and how many values it takes.
struct statement_check {
  const char* wrong = nullptr;
  std::size_t values = 0;
};

// Whether a statement that begins with these two words may run there.
constexpr const char* wrong_word(std::string_view first, std::string_view second,
                                 runs_in where) noexcept {
  constexpr std::string_view of_transactions[] = {"begin", "start",    "commit",
                                                  "end",   "rollback", "abort"};
  constexpr std::string_view of_connections[] = {
      "set", "reset", "discard", "listen", "unlisten", "prepare", "deallocate", "execute", "load"};
  constexpr std::string_view of_savepoints[] = {"savepoint", "release", "declare", "lock"};
  constexpr std::string_view temporary[] = {"temp", "temporary"};
  constexpr std::string_view only_here[] = {"local", "transaction", "constraints"};
  if (same_word(first, "copy"))
    return "postgres: this client does not do `copy`";
  if (where == runs_in::transaction) {
    if (same_word(first, "rollback") && same_word(second, "to"))
      return nullptr;
    if (one_of(first, of_transactions))
      return "postgres: a transaction ends with commit() or rollback(), not with a statement";
    if (same_word(first, "set") && one_of(second, only_here))
      return nullptr;
  } else {
    if (one_of(first, of_transactions))
      return "postgres: a transaction begins with begin(): the connection of a single statement "
             "is shared with others";
    if (one_of(first, of_savepoints))
      return "postgres: that is for a transaction, which begins with begin()";
  }
  if (one_of(first, of_connections) || (same_word(first, "create") && one_of(second, temporary)))
    return "postgres: that would change a connection which others use after this statement";
  return nullptr;
}

// Reads a whole text. `where` is where it is to run.
constexpr statement_check check_statement(std::string_view text, runs_in where) noexcept {
  using part = sql_scanner::part;
  if (text.contains('\0'))
    return {"postgres: a statement has no 0 inside"};
  sql_scanner sql(text);
  std::string_view first, second;
  std::size_t words = 0, highest = 0, different = 0;
  bool seen[256] = {}; // of the first places; more are counted by their highest alone
  bool ended = false;
  for (part next = sql.next(); next != part::end; next = sql.next()) {
    if (next == part::unfinished)
      return {"postgres: a quote or a comment has no end, or a place has no such number"};
    if (next == part::semicolon) {
      ended = true;
      continue;
    }
    if (ended)
      return {"postgres: one statement at a time"};
    if (next == part::place) {
      if (sql.number == 0)
        return {"postgres: the first value is $1"};
      highest = sql.number > highest ? sql.number : highest;
      if (sql.number <= 256 && !seen[sql.number - 1]) {
        seen[sql.number - 1] = true;
        ++different;
      }
    }
    if (words < 2 && !(words == 0 && sql.found == "(")) { // `(select ...) union (select ...)`
      (words == 0 ? first : second) = next == part::word ? sql.found : std::string_view();
      ++words;
    }
  }
  if (first.empty())
    return {"postgres: a statement begins with a word"};
  if (different != (highest < 256 ? highest : 256))
    return {"postgres: a place is left out: $1, $2 and so on, with none missing"};
  return {wrong_word(first, second, where), highest};
}

constexpr std::uint64_t hash_of(std::string_view text) noexcept {
  std::uint64_t hash = 0xcbf2'9ce4'8422'2325; // FNV-1a
  for (const char c : text)
    hash = (hash ^ static_cast<unsigned char>(c)) * 0x100'0000'01b3;
  return hash;
}

// What a statement is that does not compile: `why` stands in the compiler's message.
void statement_refused(const char* why);

// The last value of a call may be a token, which is no value of the statement.
template <class... Values>
inline constexpr std::size_t count_of_values =
    (std::size_t{0} + ... +
     (std::same_as<std::remove_cvref_t<Values>, io::cancel_token> ? 0u : 1u));

} // namespace detail

// A text that was put together while the program ran, where that has to be: a table whose name
// is a setting, a filter with any number of conditions. Whatever of it comes from a stranger can
// change what the statement does, so values still go behind it. The text lives until the call's
// task has ended. The server reads it anew each time, since nobody can say how many such texts
// there will be. A text that is wrong (see above) throws `wrong_statement` when it is used.
struct made_at_run_time {
  explicit constexpr made_at_run_time(std::string_view of) noexcept : text(of) {}
  std::string_view text;
};

// What a call has of its statement.
struct statement_text {
  std::string_view text;
  std::uint64_t hash;   // 0 for one made at run time, which is not kept
  std::uint16_t values; // that it has places for
  const char* wrong;    // of one made at run time: why it cannot be sent
};

// A statement for values of these types, to be run there: what a call takes, made from the
// literal by itself.
template <runs_in Where, class... Values>
class basic_statement {
public:
  template <std::size_t N>
  // NOLINTNEXTLINE(google-explicit-constructor)
  consteval basic_statement(const char (&literal)[N])
      : said_{{literal, N - 1}, detail::hash_of({literal, N - 1}), 0, nullptr} {
    if (literal[N - 1] != '\0')
      detail::statement_refused("postgres: an array of characters is no text");
    const auto found = detail::check_statement(said_.text, Where);
    if (found.wrong != nullptr)
      detail::statement_refused(found.wrong);
    if (found.values != detail::count_of_values<Values...>)
      detail::statement_refused("postgres: the statement has places ($1, $2, ...) for another "
                                "number of values than stand behind it");
    said_.values = static_cast<std::uint16_t>(found.values);
  }
  // NOLINTNEXTLINE(google-explicit-constructor)
  constexpr basic_statement(made_at_run_time made) noexcept : said_{made.text, 0, 0, nullptr} {
    const auto found = detail::check_statement(made.text, Where);
    said_.wrong = found.wrong;
    if (said_.wrong == nullptr && found.values != detail::count_of_values<Values...>)
      said_.wrong = "postgres: the statement has places for another number of values";
    said_.values = static_cast<std::uint16_t>(found.values);
  }

  [[nodiscard]] constexpr const statement_text& said() const noexcept { return said_; }

private:
  statement_text said_;
};

// As a parameter: the values say which types it is for, and the literal does not.
template <runs_in Where, class... Values>
using statement = basic_statement<Where, std::type_identity_t<Values>...>;

} // namespace vtr::postgres
