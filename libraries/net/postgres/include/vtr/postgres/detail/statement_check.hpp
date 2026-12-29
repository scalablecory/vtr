// What a statement's text says of itself: how many values it takes, whether it may run where it is
// going to, what it would leave on its connection, and whether it only reads. statement.hpp has it
// done by the compiler for every literal. The two enumerations are the library's, for
// statement.hpp, which includes this file.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/postgres/detail/sql_scanner.hpp>

namespace vtr::postgres {

// Where a statement is going to run: a word can be right in one of them alone.
enum class runs_in : std::uint8_t { shared_connection, transaction };

// What is left of a statement that has begun and did not come to its end.
enum class statement_effect : std::uint8_t {
  reads,     // nothing, whatever became of it
  changes,   // all or nothing
  may_commit // a part, also when the server says that it failed: a procedure commits as it goes
};

namespace detail {

// What is wrong with a text, or null; how many values it takes; and what it does.
struct statement_check {
  const char* wrong = nullptr;
  std::size_t values = 0;
  statement_effect effect = statement_effect::changes;
};

inline constexpr const char* changes_connection =
    "postgres: that would change a connection which others use after this statement";

// Looks at a statement's parts, one after the other, for what leaves something behind on its
// connection and does not show in the first word: temporary tables and views, and set_config().
class leftovers {
public:
  // `found` is empty for a place and a text.
  constexpr void see(std::string_view found) noexcept {
    const std::string_view name =
        found.starts_with('"') && found.size() >= 2 ? found.substr(1, found.size() - 2) : found;
    if (parts_ == 0) {
      creates_ = same_word(found, "create");
      declares_ = same_word(found, "declare");
    }
    if (one_of(found, {"temp", "temporary"})) {
      // `insert into temp` is about a table of that name; `select ... into temp x` makes one.
      const std::string_view before = one_of(last_, {"local", "global"}) ? older_ : last_;
      const bool into = same_word(before, "into") && !one_of(older_, {"insert", "merge"});
      if (creates_ || into)
        wrong_ = changes_connection;
    }
    if (declares_ && same_word(found, "hold") && same_word(last_, "with"))
      wrong_ = "postgres: a cursor `with hold` stays on a connection which others use after this";
    if (found == "." && same_word(last_, "pg_temp"))
      wrong_ = changes_connection;
    if (found == "(") {
      if (same_word(last_, "set_config") && !in_config_) {
        in_config_ = true;
        config_deep_ = deep_;
      }
      ++deep_;
    } else if (found == ")") {
      --deep_;
      if (in_config_ && deep_ == config_deep_) {
        in_config_ = false;
        if (!same_word(last_, "true") || older_ != ",")
          wrong_ = "postgres: set_config() without a plain `true` as its last value changes a "
                   "connection which others use after this statement";
      }
    }
    creates_ = creates_ && one_of(found, {"create", "or", "replace", "local", "global"});
    older_ = last_;
    last_ = name;
    ++parts_;
  }
  [[nodiscard]] constexpr const char* wrong() const noexcept { return wrong_; }

private:
  std::string_view last_, older_; // of the parts seen; the quotes of a name are off
  std::size_t parts_ = 0;
  bool creates_ = false;  // nothing but `create` and what may stand before `temp` so far
  bool declares_ = false; // the first word is `declare`
  bool in_config_ = false;
  std::size_t deep_ = 0, config_deep_ = 0; // of parentheses
  const char* wrong_ = nullptr;
};

// Words of the language, and types, behind which a parenthesis calls nothing.
inline constexpr std::string_view words_before_parenthesis[] = {
    "all",     "and",     "any",       "array",       "as",           "between",   "by",
    "case",    "char",    "decimal",   "distinct",    "else",         "except",    "exists",
    "filter",  "from",    "group",     "having",      "in",           "intersect", "is",
    "join",    "lateral", "like",      "limit",       "materialized", "not",       "numeric",
    "offset",  "on",      "or",        "over",        "partition",    "row",       "select",
    "some",    "then",    "timestamp", "timestamptz", "union",        "using",     "values",
    "varchar", "when",    "where"};
// Functions of PostgreSQL's own that only give a value.
inline constexpr std::string_view functions_that_read[] = {"abs",
                                                           "array_agg",
                                                           "avg",
                                                           "cast",
                                                           "ceil",
                                                           "coalesce",
                                                           "concat",
                                                           "count",
                                                           "date_trunc",
                                                           "dense_rank",
                                                           "extract",
                                                           "floor",
                                                           "generate_series",
                                                           "greatest",
                                                           "json_agg",
                                                           "jsonb_agg",
                                                           "json_build_object",
                                                           "jsonb_build_object",
                                                           "least",
                                                           "length",
                                                           "lower",
                                                           "max",
                                                           "min",
                                                           "now",
                                                           "nullif",
                                                           "rank",
                                                           "round",
                                                           "row_number",
                                                           "string_agg",
                                                           "substring",
                                                           "sum",
                                                           "to_char",
                                                           "trim",
                                                           "unnest",
                                                           "upper"};

// Finds out what a statement may leave behind, from its parts.
class effect_finder {
public:
  // `found` is empty for a place.
  constexpr void see(std::string_view found, bool is_word) noexcept {
    if (first_.empty() && found != "(") {
      first_ = is_word ? found : "?";
      reads_ = one_of(first_, {"select", "show", "values", "table"});
      commits_ = one_of(first_, {"call", "do", "vacuum", "reindex", "cluster", "analyze"});
    }
    if (is_word && same_word(found, "into")) // it makes a table
      reads_ = false;
    if (is_word && same_word(found, "concurrently"))
      commits_ = true;
    if (found == "(" && reads_ && could_write())
      reads_ = false;
    older_ = last_;
    last_ = found;
    last_is_word_ = is_word;
  }
  [[nodiscard]] constexpr statement_effect effect() const noexcept {
    return reads_     ? statement_effect::reads
           : commits_ ? statement_effect::may_commit
                      : statement_effect::changes;
  }

private:
  // Whether a parenthesis behind the last part calls something of which nobody here knows what it
  // does. A name in quotes and one behind a schema are somebody's own.
  [[nodiscard]] constexpr bool could_write() const noexcept {
    if (!last_is_word_)
      return last_.starts_with('"');
    return older_ == "." ||
           (!one_of(last_, words_before_parenthesis) && !one_of(last_, functions_that_read));
  }

  std::string_view first_, last_, older_;
  bool last_is_word_ = false;
  bool reads_ = false, commits_ = false;
};

// Whether a statement that begins with these words may run there.
constexpr const char* wrong_word(std::string_view first, std::string_view second,
                                 std::string_view third, runs_in where) noexcept {
  constexpr std::string_view of_transactions[] = {"begin", "start",    "commit",
                                                  "end",   "rollback", "abort"};
  constexpr std::string_view of_connections[] = {
      "set", "reset", "discard", "listen", "unlisten", "prepare", "deallocate", "execute", "load"};
  constexpr std::string_view of_savepoints[] = {"savepoint", "release", "declare", "lock"};
  constexpr std::string_view of_nothing[] = {"work", "transaction"};
  constexpr std::string_view only_here[] = {"local", "transaction", "constraints"};
  if (same_word(first, "copy"))
    return "postgres: this client does not do `copy`";
  if (where == runs_in::transaction) {
    if (same_word(first, "rollback") &&
        same_word(one_of(second, of_nothing) ? third : second, "to"))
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
  return one_of(first, of_connections) ? changes_connection : nullptr;
}

// Reads a whole text. `where` is where it is to run.
constexpr statement_check check_statement(std::string_view text, runs_in where) noexcept {
  using part = sql_scanner::part;
  if (text.contains('\0'))
    return {"postgres: a statement has no 0 inside"};
  sql_scanner sql(text);
  std::string_view first[3]; // of its parts, those that are words
  leftovers left;
  effect_finder effect;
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
    const std::string_view found = next == part::place ? std::string_view() : sql.found;
    left.see(found);
    effect.see(found, next == part::word);
    if (words < 3 && !(words == 0 && sql.found == "(")) // `(select ...) union (select ...)`
      first[words++] = next == part::word ? sql.found : std::string_view();
  }
  if (first[0].empty())
    return {"postgres: a statement begins with a word"};
  if (different != (highest < 256 ? highest : 256))
    return {"postgres: a place is left out: $1, $2 and so on, with none missing"};
  const char* const wrong = wrong_word(first[0], first[1], first[2], where);
  return {wrong != nullptr ? wrong : left.wrong(), highest, effect.effect()};
}

} // namespace detail
} // namespace vtr::postgres
