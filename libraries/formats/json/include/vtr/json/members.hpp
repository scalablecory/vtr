// `json::members()`: a struct described by all of its members, under the names that they have
// in C++ (decision 0255 item 3).
//
//   struct settings {
//     std::string target;
//     std::uint16_t keep_days = 30;
//     static constexpr auto json =
//         json::members(json::or_default(&settings::keep_days), json::refuse_unknown);
//   };
//
// Its arguments are what is special about some members, in any order: `or_default`, `at_most` and
// `null_when_empty` (fields.hpp) and `refuse_unknown`. Every other member is as `fields` has it:
// required, unless it is a `std::optional`.
//
// Two things to know. Renaming a member changes the JSON. And a member that is added later is
// in the JSON at once, also one that nobody outside should see: for an answer that strangers
// read, `fields` is the careful choice, since it names what goes out.
//
// The struct has no base, no constructor, no private member, no array written with brackets
// (`std::array` and `bounded` are no such) and at most 32 members, whose names are ASCII.
// Anything else does not compile, and the message says what to do. The names are found by
// `vtr/members/members.hpp`.
#pragma once

#include <concepts>
#include <cstddef>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/json/fields.hpp>
#include <vtr/members/members.hpp>

namespace vtr::json {
namespace detail {

using vtr::members::most_members;
using vtr::members::tie_members;

// One member of `T` in a description that `members` made: found by its place.
template <class T, std::size_t I, class M>
struct placed_field {
  using owner = T;
  using member_type = M;
  std::string_view name;
  bool keeps_default;
  std::size_t limit;
  bool null_when_empty;
  template <class O>
  static constexpr auto& in(O& object) noexcept {
    return std::get<I>(tie_members<vtr::members::count_of<T>>(object));
  }
};

// What the words say of one member, together.
struct said {
  bool keeps_default = false;
  std::size_t limit = no_limit;
  bool null_when_empty = false;
};

template <std::size_t I, class T, class M>
consteval void take_word(const member_word<T, M>& word, said& all) {
  if (!vtr::members::is_member_at<I>(word.member))
    return;
  all.keeps_default = all.keeps_default || word.keeps_default;
  all.limit = word.limit != no_limit ? word.limit : all.limit;
  all.null_when_empty = all.null_when_empty || word.null_when_empty;
}
template <std::size_t I, class T, class... W>
consteval void take_word(const member_words<W...>& words, said& all) {
  std::apply([&](const auto&... word) { (take_word<I, T>(word, all), ...); }, words.all);
}

// What a word says of a struct that is not `T`: a mistake that would be silent.
template <class T, class W>
inline constexpr bool speaks_of = false;
template <class T, class M>
inline constexpr bool speaks_of<T, member_word<T, M>> = true;
template <class T, class... W>
inline constexpr bool speaks_of<T, member_words<W...>> = (speaks_of<T, W> && ...);

template <class T, std::size_t I, class... W>
consteval auto place_field(const std::tuple<W...>& words) {
  said all;
  std::apply([&](const auto&... word) { (take_word<I, T>(word, all), ...); }, words);
  constexpr std::string_view name = vtr::members::name_of<T, I>;
  if (!plain_name(name))
    fields_refused("json::members: a member's name is not ASCII; describe the struct with "
                   "json::fields");
  return placed_field<T, I, vtr::members::type_of<T, I>>{name, all.keeps_default, all.limit,
                                                         all.null_when_empty};
}

} // namespace detail

// What `members(...)` returns: the words, until the struct is whole and its members can be
// looked at.
template <bool Refuse, class... W>
struct member_list {
  using describes_all_members = void;
  std::tuple<W...> words;

  // The description of `T`, the struct that this stands in.
  template <class T>
  consteval auto for_type() const {
    using vtr::members::fault;
    constexpr fault found = vtr::members::fault_of<T>();
    static_assert(found != fault::not_plain,
                  "json::members: the struct has a constructor, or a member that is not public; "
                  "describe it with json::fields");
    static_assert(found != fault::has_base,
                  "json::members: the struct has a base; describe it with json::fields");
    static_assert(found != fault::too_many,
                  "json::members: more than 32 members; describe the struct with json::fields");
    static_assert(found != fault::bracket_array,
                  "json::members: a member is an array written with brackets, or cannot be made "
                  "from {}; take a std::array, or describe the struct with json::fields");
    static_assert((detail::speaks_of<T, W> && ...),
                  "json::members: a word names a member of another struct");
    return [&]<std::size_t... I>(std::index_sequence<I...>) {
      return field_list<Refuse, decltype(detail::place_field<T, I>(words))...>{
          {detail::place_field<T, I>(words)...}};
    }(std::make_index_sequence<vtr::members::count_of<T>>{});
  }
};

namespace detail {

template <class W>
consteval auto word_of(const W& word) {
  if constexpr (std::same_as<W, refuse_unknown_t>)
    return std::tuple<>{};
  else
    return std::tuple<W>{word};
}

} // namespace detail

// The description of the struct that it stands in (the top of this file).
template <class... W>
consteval auto members(const W&... words) {
  constexpr bool refuse = (std::same_as<W, refuse_unknown_t> || ...);
  return std::apply(
      [](const auto&... word) {
        return member_list<refuse, std::remove_cvref_t<decltype(word)>...>{{word...}};
      },
      std::tuple_cat(detail::word_of(words)...));
}

} // namespace vtr::json
