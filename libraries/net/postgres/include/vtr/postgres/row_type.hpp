// How the columns of an answer become a program's own type.
//
// A plain struct takes each column into the member of the same name, in whatever order they
// stand; all members have a column and all columns a member. Any other type of value.hpp takes
// the one column that there is, whatever its name:
//
//   struct product { std::int64_t id; std::string_view name; };
//   shop.all<product>("select id, name from products");
//   shop.one<std::int64_t>("select count(*) from products");
//
// Names and types are compared once for each statement on a connection (`match`), and each row
// then only has the lengths of its values looked at (`fits`), so that taking it apart (`get`)
// cannot fail.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/members/members.hpp>
#include <vtr/postgres/message.hpp>
#include <vtr/postgres/value.hpp>

namespace vtr::postgres {

namespace detail {

// One column that a type takes.
struct wanted_column {
  std::string_view name; // empty: whatever its name is
  const char* type;      // in words
  bool (*comes_from)(std::uint32_t type) noexcept;
  bool (*fits)(std::span<const std::byte> bytes) noexcept;
  bool may_be_null;
};

template <class T>
inline constexpr bool is_plain_struct = !receivable<T> && std::is_class_v<T>;

template <class T>
consteval std::size_t columns_of() {
  if constexpr (is_plain_struct<T>) {
    constexpr auto found = members::fault_of<T>();
    static_assert(found != members::fault::not_plain,
                  "postgres: the struct has a constructor, or a member that is not public");
    static_assert(found != members::fault::has_base, "postgres: the struct has a base");
    static_assert(found != members::fault::too_many, "postgres: more than 32 members");
    static_assert(found != members::fault::bracket_array,
                  "postgres: a member is an array written with brackets");
    static_assert(members::count_of<T> > 0, "postgres: the struct has no members");
    return members::count_of<T>;
  } else {
    static_assert(receivable<T>, "postgres: no column of an answer becomes this type: see "
                                 "vtr/postgres/value.hpp for those that do");
    return 1;
  }
}

template <class M>
consteval wanted_column wanted(std::string_view name) {
  static_assert(receivable<M>, "postgres: no column of an answer becomes this member's type: see "
                               "vtr/postgres/value.hpp for those that do");
  if constexpr (receivable<M>)
    return {name, wire<M>::name, &wire<M>::comes_from, &wire<M>::fits, wire<M>::may_be_null};
  else
    return {};
}

template <class T>
inline constexpr auto wanted_by = []<std::size_t... I>(std::index_sequence<I...>) {
  if constexpr (is_plain_struct<T>)
    return std::array{wanted<members::type_of<T, I>>(members::name_of<T, I>)...};
  else
    return std::array{wanted<T>({})};
}(std::make_index_sequence<columns_of<T>()>{});

// Which member takes a column. A jsonb has the number of its form in front, which is no part of
// its text.
struct column_place {
  std::uint8_t member;
  std::uint8_t skipped; // bytes in front of the value
};

// Why the columns do not fit, for the sentence that says so.
struct mismatch {
  enum class what : std::uint8_t {
    no_member,      // `column` has none of its name
    no_column,      // `member` has none of its name
    twice,          // two columns are called `column`
    type,           // `column` has the type `type`, and the member takes `wants`
    number,         // one value was asked for, and there are more columns, or none
    no_rows,        // the statement is one that gives no rows at all
    null_value,     // of a row: `member` has to have a value
    wrong_value,    // of a row: what came for `member` is none for it
    broken_message, // of the server's
  };
  what why;
  std::string_view column; // looks into the server's message
  std::string_view member;
  const char* wants;
  std::uint32_t type;
};

// Finds the place of each column of a RowDescription's body, in the order of the answer.
// `places` has as many as `wanted`.
std::optional<mismatch> match(std::span<const std::byte> description,
                              std::span<const wanted_column> wanted,
                              std::span<column_place> places) noexcept;

// Whether the body of a DataRow has these columns, each with a value that its type can have.
enum class row_check : std::uint8_t {
  good,
  null_value,     // where a member cannot be without one
  wrong_value,    // a time that is infinite
  broken_message, // of the server's
};
struct checked_row {
  row_check what;
  std::string_view member = {}; // the first that has no value, or a wrong one
};
checked_row check_row(std::span<const std::byte> body, std::span<const wanted_column> wanted,
                      std::span<const column_place> places) noexcept;

// Says what a mismatch is, and what to write instead, in one line in `room`. What does not fit
// is left out.
std::string_view explain(const mismatch& what, std::span<char> room) noexcept;

// The T of a row that check_row found good.
template <class T, std::size_t N>
T row_as(std::span<const std::byte> body, const std::array<column_place, N>& places) noexcept {
  std::array<std::span<const std::byte>, N> cells;
  values_reader values(body);
  for (const column_place& place : places) {
    const auto bytes = values.next();
    cells[place.member] = bytes.data() == nullptr ? bytes : bytes.subspan(place.skipped);
  }
  if constexpr (is_plain_struct<T>)
    return [&]<std::size_t... I>(std::index_sequence<I...>) {
      return T{wire<members::type_of<T, I>>::get(cells[I])...};
    }(std::make_index_sequence<N>{});
  else
    return wire<T>::get(cells[0]);
}

} // namespace detail

// What an answer's rows can be taken as: a plain struct whose members a column can become, or
// one such value by itself.
template <class T>
concept row_type =
    std::same_as<T, std::remove_cvref_t<T>> && (detail::receivable<T> || std::is_class_v<T>);

} // namespace vtr::postgres
