// An enumeration as a JSON string: its values' names, in a function beside the type.
//
//   enum class level { debug, info, error };
//   constexpr auto json_names(level) {
//     return json::names("debug", level::debug, "info", level::info, "error", level::error);
//   }
//
// Then a `level` is a member like any other, in a list, a map or an optional too. The function
// is found in the namespace of the enumeration; for one that is declared in a class it is a
// `friend` of that class. A text that is none of the names is refused with
// `error::unknown_name`, and the failure has the names (bind.hpp's `named_read_failure`). A
// value that has no name here cannot be written: `error::unnamed_value`. A name is any text in
// UTF-8. Two values with one name, or one value under two names, do not compile.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace vtr::json {

// What `names(...)` returns.
template <class E, std::size_t N>
struct name_list {
  // One value and what a JSON calls it.
  struct entry {
    std::string_view name;
    E value;
  };
  std::array<entry, N> entries;
};

namespace detail {

template <class T>
struct is_name_list : std::false_type {};
template <class E, std::size_t N>
struct is_name_list<name_list<E, N>> : std::true_type {
  using value_type = E;
};

// Not constexpr: called while the list is built, it makes that no constant expression, and
// the compiler's note names this function and its message.
inline void names_refused(const char* why) { (void)why; }

} // namespace detail

// The names of an enumeration's values: name, value, name, value, ...
template <class E, class... Rest>
  requires std::is_enum_v<E>
consteval auto names(std::string_view name, E value, const Rest&... rest) {
  static_assert(sizeof...(Rest) % 2 == 0, "json::names: a name and a value, in turn");
  constexpr std::size_t count = 1 + sizeof...(Rest) / 2;
  name_list<E, count> list{};
  list.entries[0] = {name, value};
  const auto others = std::tuple<const Rest&...>(rest...);
  [&]<std::size_t... I>(std::index_sequence<I...>) {
    static_assert((std::same_as<std::tuple_element_t<2 * I + 1, std::tuple<Rest...>>, E> && ...),
                  "json::names: the values are of one enumeration");
    ((list.entries[I + 1] = {std::string_view(std::get<2 * I>(others)),
                             std::get<2 * I + 1>(others)}),
     ...);
  }(std::make_index_sequence<count - 1>{});
  for (std::size_t i = 0; i < count; ++i)
    for (std::size_t j = 0; j < i; ++j) {
      if (list.entries[i].name == list.entries[j].name)
        detail::names_refused("json::names: two values with one name");
      if (list.entries[i].value == list.entries[j].value)
        detail::names_refused("json::names: one value under two names");
    }
  return list;
}

// An enumeration that has a `json_names`.
template <class E>
concept named = std::is_enum_v<E> && requires(E value) {
  requires std::same_as<typename detail::is_name_list<decltype(json_names(value))>::value_type, E>;
};

namespace detail {

template <named E>
inline constexpr auto names_of = json_names(E{});

// The names in their order, as "debug, info, error", made while compiling.
template <named E>
inline constexpr auto joined_names = [] {
  constexpr std::size_t size = [] {
    std::size_t bytes = 0;
    for (const auto& entry : names_of<E>.entries)
      bytes += entry.name.size() + 2;
    return bytes - 2;
  }();
  std::array<char, size> text{};
  std::size_t at = 0;
  for (const auto& entry : names_of<E>.entries) {
    if (at > 0) {
      text[at++] = ',';
      text[at++] = ' ';
    }
    for (const char c : entry.name)
      text[at++] = c;
  }
  return text;
}();

} // namespace detail
} // namespace vtr::json
