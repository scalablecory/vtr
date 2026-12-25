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
// Its arguments are what is special about some members, in any order: `or_default` and
// `at_most` (fields.hpp) and `refuse_unknown`. Every other member is as `fields` has it:
// required, unless it is a `std::optional`.
//
// Two things to know. Renaming a member changes the JSON. And a member that is added later is
// in the JSON at once, also one that nobody outside should see: for an answer that strangers
// read, `fields` is the careful choice, since it names what goes out.
//
// The struct has no base, no constructor, no private member, no array written with brackets
// (`std::array` and `bounded` are no such) and at most 32 members, whose names are ASCII.
// Anything else does not compile, and the message says what to do. The names are read from
// the text that the compiler gives for a function's signature.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/json/detail/tie_members.hpp>
#include <vtr/json/fields.hpp>

namespace vtr::json {
namespace detail {

inline constexpr std::size_t most_members = 32;

// Converts to whatever a member of `T` may be: used in unevaluated initializers alone, to
// count them. The body never runs; it is there because a member's own constructor, which is
// instantiated to see whether it fits, calls it, and Clang warns of a call to no body.
template <class T>
struct any_member {
  template <class M>
    requires(!std::same_as<std::remove_cvref_t<M>, T>)
  constexpr operator M() const noexcept { // NOLINT(google-explicit-constructor)
    __builtin_unreachable();
  }
};
// Converts to a base of `T` alone.
template <class T>
struct any_base {
  template <class B>
    requires(std::is_base_of_v<B, T> && !std::same_as<B, T>)
  constexpr operator B() const noexcept; // NOLINT(google-explicit-constructor)
};

template <class T, std::size_t... I>
consteval bool takes(std::index_sequence<I...>) {
  return requires { T{(static_cast<void>(I), any_member<T>{})...}; };
}
// Whether `T` takes initializers for the members before and after one that is `{}`: an array
// written with brackets takes several of them, and `{}` for all of it.
template <class T, std::size_t... Before, std::size_t... After>
consteval bool takes_around(std::index_sequence<Before...>, std::index_sequence<After...>) {
  return requires {
    T{(static_cast<void>(Before), any_member<T>{})...,
      {},
      (static_cast<void>(After), any_member<T>{})...};
  };
}

// The largest number of initializers that `T` takes, up to one more than `most_members`.
template <class T>
consteval std::size_t count_members() {
  std::size_t most = 0;
  [&]<std::size_t... N>(std::index_sequence<N...>) {
    ((takes<T>(std::make_index_sequence<N>{}) ? static_cast<void>(most = N) : void()), ...);
  }(std::make_index_sequence<most_members + 2>{});
  return most;
}
template <class T>
inline constexpr std::size_t members_in = count_members<T>();

template <class T>
consteval bool has_bracket_array() {
  bool found = false;
  [&]<std::size_t... I>(std::index_sequence<I...>) {
    ((takes_around<T>(std::make_index_sequence<I>{},
                      std::make_index_sequence<members_in<T> - I - 1>{})
          ? void()
          : static_cast<void>(found = true)),
     ...);
  }(std::make_index_sequence<members_in<T>>{});
  return found;
}

// A `T` that is nowhere: only addresses inside it are taken, in constant expressions, for the
// compiler to name. It is in no program.
template <class T>
struct nowhere_box {
  T value;
};
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wundefined-var-template"
#pragma clang diagnostic ignored "-Wundefined-internal"
#endif
template <class T>
extern const nowhere_box<T> nowhere;

template <class P>
struct address {
  P at;
};

template <class T, std::size_t I>
consteval auto address_of_member() {
  return address<decltype(&std::get<I>(tie_members<members_in<T>>(nowhere<T>.value)))>{
      &std::get<I>(tie_members<members_in<T>>(nowhere<T>.value))};
}

// The name of the member whose address is `At`, at the end of this signature's text:
//   Clang: ... [At = address<const int *>{&nowhere.value.workers}]
//   GCC:   ... [with auto At = address<const int*>{(&
//   nowhere<T>.nowhere_box<T>::value.T::workers)}]
template <auto At>
consteval std::string_view member_name() {
  std::string_view text = __PRETTY_FUNCTION__;
  text = text.substr(0, text.rfind('}'));
  if (text.ends_with(')'))
    text.remove_suffix(1);
  return text.substr(text.find_last_of(".:") + 1);
}

// The name as an object of its own: a view into the signature would keep all of its text in
// the program.
template <class T, std::size_t I>
inline constexpr auto kept_name = [] {
  constexpr std::string_view name = member_name<address_of_member<T, I>()>();
  std::array<char, name.size()> out{};
  for (std::size_t i = 0; i < name.size(); ++i)
    out[i] = name[i];
  return out;
}();

struct name_check {
  int workers;
};
static_assert(member_name<address_of_member<name_check, 0>()>() == "workers",
              "json::members: this compiler writes a signature in a form that is not known "
              "here; describe the struct with json::fields");

// Whether the member that `pointer` names is the `I`th.
template <std::size_t I, class T, class M>
consteval bool is_member_at(M T::* pointer) {
  using at = std::remove_cvref_t<decltype(*address_of_member<T, I>().at)>;
  if constexpr (std::same_as<at, M>)
    return &(nowhere<T>.value.*pointer) == address_of_member<T, I>().at;
  else
    return false;
}
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

// One member of `T` in a description that `members` made: found by its place.
template <class T, std::size_t I, class M>
struct placed_field {
  using owner = T;
  using member_type = M;
  std::string_view name;
  bool keeps_default;
  std::size_t limit;
  template <class O>
  static constexpr auto& in(O& object) noexcept {
    return std::get<I>(tie_members<members_in<T>>(object));
  }
};

template <std::size_t I, class T, class M>
consteval void take_word(const member_word<T, M>& word, bool& keeps, std::size_t& limit) {
  if (!is_member_at<I>(word.member))
    return;
  keeps = keeps || word.keeps_default;
  limit = word.limit != no_limit ? word.limit : limit;
}
template <std::size_t I, class T, class... W>
consteval void take_word(const member_words<W...>& words, bool& keeps, std::size_t& limit) {
  std::apply([&](const auto&... word) { (take_word<I, T>(word, keeps, limit), ...); }, words.all);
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
  using member = std::remove_reference_t<decltype(std::get<I>(
      tie_members<members_in<T>>(std::declval<T&>())))>;
  constexpr const auto& name = kept_name<T, I>;
  bool keeps = false;
  std::size_t limit = no_limit;
  std::apply([&](const auto&... word) { (take_word<I, T>(word, keeps, limit), ...); }, words);
  const std::string_view text(name.data(), name.size());
  if (!plain_name(text))
    fields_refused("json::members: a member's name is not ASCII; describe the struct with "
                   "json::fields");
  return placed_field<T, I, member>{text, keeps, limit};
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
    static_assert(std::is_aggregate_v<T>,
                  "json::members: the struct has a constructor, or a member that is not public; "
                  "describe it with json::fields");
    static_assert(
        !requires { T{detail::any_base<T>{}}; },
        "json::members: the struct has a base; describe it with json::fields");
    static_assert(detail::members_in<T> <= detail::most_members,
                  "json::members: more than 32 members; describe the struct with json::fields");
    static_assert(detail::members_in<T> > detail::most_members || !detail::has_bracket_array<T>(),
                  "json::members: a member is an array written with brackets, or cannot be made "
                  "from {}; take a std::array, or describe the struct with json::fields");
    static_assert((detail::speaks_of<T, W> && ...),
                  "json::members: a word names a member of another struct");
    return [&]<std::size_t... I>(std::index_sequence<I...>) {
      return field_list<Refuse, decltype(detail::place_field<T, I>(words))...>{
          {detail::place_field<T, I>(words)...}};
    }(std::make_index_sequence<detail::members_in<T>>{});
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
