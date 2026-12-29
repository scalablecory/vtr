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
//     and their like, a temporary table, set_config() for longer than a transaction. The
//     connection is shared, so it would fall on whoever comes next.
//
// What a function does when a statement calls it, and what stands inside `do $$ ... $$`, the
// compiler does not see. One that changes its connection for longer than its transaction (another
// role, a temporary table, an advisory lock) changes it for others, and nobody is told: do that
// on a database object of its own with one connection. Two things are noticed: a transaction left
// open, and another reading of texts (client_encoding, standard_conforming_strings). Then the
// connection is closed.
//
// The compiler also sees whether a statement only reads, which decides what a call says when its
// answer never came (error.hpp): a `select` that calls a function which is not one of a few of
// PostgreSQL's own counts as one that writes. A view or an operator behind which somebody has put
// a function that writes is not seen.
//
// The text of a literal stays for as long as the program runs, so a statement is a pointer to
// it, and its hash is worked out by the compiler.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <vtr/io/cancel.hpp>
#include <vtr/postgres/detail/statement_check.hpp>

namespace vtr::postgres {

namespace detail {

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
  statement_effect effect = statement_effect::changes;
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
    said_.effect = found.effect;
  }
  // NOLINTNEXTLINE(google-explicit-constructor)
  constexpr basic_statement(made_at_run_time made) noexcept : said_{made.text, 0, 0, nullptr} {
    const auto found = detail::check_statement(made.text, Where);
    said_.wrong = found.wrong;
    if (said_.wrong == nullptr && found.values != detail::count_of_values<Values...>)
      said_.wrong = "postgres: the statement has places for another number of values";
    said_.values = static_cast<std::uint16_t>(found.values);
    said_.effect = found.effect;
  }

  [[nodiscard]] constexpr const statement_text& said() const noexcept { return said_; }

private:
  statement_text said_;
};

// As a parameter: the values say which types it is for, and the literal does not.
template <runs_in Where, class... Values>
using statement = basic_statement<Where, std::type_identity_t<Values>...>;

} // namespace vtr::postgres
