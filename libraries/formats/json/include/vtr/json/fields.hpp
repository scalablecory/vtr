// How a C++ type says what JSON it maps to (decision 0110): a constexpr list of member
// names and member pointers, beside the members.
//
//   struct item {
//     std::optional<std::uint32_t> id;
//     json::bounded<char, 32> name;
//     static constexpr auto json = vtr::json::fields("id", &item::id, "name", &item::name);
//   };
//
// `json::members()` (members.hpp) is the short form, which takes the names from the struct.
//
// A type the application cannot edit is described by a function found by argument-
// dependent lookup in its namespace: `constexpr auto json_fields(json::type_t<T>)`
// returning a `fields(...)`. `described<T>` holds for either; the member wins when both
// exist. A last argument `json::refuse_unknown` makes a member the type does not name a
// refusal on read (by default it is skipped).
//
// Three words may stand around a member pointer (decision 0255 item 3), one in the other for
// several: `json::or_default(&settings::port)`, a member that may be absent and then keeps
// the value that the struct gives it; `json::at_most(20, &wish::name)`, the most elements of
// a list, names of a map or bytes of a text; and `json::null_when_empty(&page::next)`, an
// optional member that is written as `null` when it is empty.
//
// Member types (decision 0108 item 1): every integer type but `bool` and the character types,
// `double`, `float`, `bool`, `std::string_view`, `json::bounded<char, N>` (text), an enumeration
// that has its names beside it (a string: names.hpp), `std::optional<M>` (an optional member:
// omitted on write when empty, absent or `null` on read), a described type (an object), and arrays:
// `json::bounded<M, N>` in and out, `std::span<const M>` too (read into the caller's store),
// `std::array<M, N>` out only. Where there is a heap also `std::string`, `std::vector<M>` and
// `std::map<std::string, M>`, an object with any names; they are known by their shape, not by an
// include. Any other class with `size()`, `begin()` and `end()` (a `std::set`, a list that makes
// each element as it is reached) is an array out only. (bind.hpp's `writable` and `readable`;
// another member type is a compile error where the type is read or written.) A name that is empty,
// repeated, or holds a byte JSON would escape or one past ASCII is a compile error here, so the
// writer writes names as they are and the reader matches them with `raw_equals`; so is one member
// under two names, which would let a body set it twice. `fields()` (or `fields(refuse_unknown)`)
// describes a type with no members.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/json/bounded.hpp>
#include <vtr/json/writer.hpp> // detail::character

namespace vtr::json {

// A type as an argument, for `json_fields(json::type_t<T>)` (found in T's namespace).
template <class T>
struct type_t {};

// `fields(...)`'s last argument: a member the type does not name is refused on read.
struct refuse_unknown_t {};
inline constexpr refuse_unknown_t refuse_unknown{};

// The limit of a member that has none.
inline constexpr std::size_t no_limit = ~std::size_t{0};

// One described member: its JSON name and where it is in `C`.
template <class C, class M>
struct field {
  using owner = C;
  using member_type = M;
  std::string_view name;
  M C::* member;
  static constexpr bool keeps_default = false;
  static constexpr std::size_t limit = no_limit;
  static constexpr bool null_when_empty = false;
};

// One described member with a word around it: `or_default`, `at_most` or `null_when_empty`.
template <class C, class M>
struct worded_field {
  using owner = C;
  using member_type = M;
  std::string_view name;
  M C::* member;
  bool keeps_default;
  std::size_t limit;
  bool null_when_empty;
};

// What the words around one member return; an argument of `fields` in the place of its
// member pointer, and of `members`.
template <class C, class M>
struct member_word {
  M C::* member;
  bool keeps_default = false;
  std::size_t limit = no_limit;
  bool null_when_empty = false;
};
// What `or_default` returns for several members; an argument of `members`.
template <class... W>
struct member_words {
  std::tuple<W...> all;
};

// `member` may be absent, and then keeps the value that the struct gives it. One that is
// there as `null` is still of the wrong type, but for a `std::optional`, which it empties.
template <class C, class M>
consteval member_word<C, M> or_default(M C::* member) {
  return {member, true, no_limit};
}
template <class C, class M>
consteval member_word<C, M> or_default(member_word<C, M> member) {
  return {member.member, true, member.limit, member.null_when_empty};
}
template <class First, class Second, class... Rest>
consteval auto or_default(First first, Second second, Rest... rest) {
  return member_words{std::tuple{or_default(first), or_default(second), or_default(rest)...}};
}

// A list with more than `most` elements, a map with more names or a text of more bytes is
// refused (`error::too_long`) before memory is taken for it.
template <class C, class M>
consteval member_word<C, M> at_most(std::size_t most, M C::* member) {
  return {member, false, most};
}
template <class C, class M>
consteval member_word<C, M> at_most(std::size_t most, member_word<C, M> member) {
  return {member.member, member.keeps_default, most, member.null_when_empty};
}

// A `std::optional` that is empty is written as `null`; without the word it is left out.
// Reading is as ever: absent and `null` both leave it empty.
template <class C, class M>
consteval member_word<C, M> null_when_empty(member_word<C, M> member) {
  static_assert(
      requires(const M& m) { m.has_value(); },
      "json::null_when_empty: the member is no std::optional, so it is never empty");
  return {member.member, member.keeps_default, member.limit, true};
}
template <class C, class M>
consteval member_word<C, M> null_when_empty(M C::* member) {
  return null_when_empty(member_word<C, M>{member});
}

// What `fields(...)` returns: the members in order, and whether unknown ones are refused.
template <bool Refuse, class... F>
struct field_list {
  static constexpr bool refuses_unknown = Refuse;
  static constexpr std::size_t size = sizeof...(F);
  std::tuple<F...> items;
};

namespace detail {

template <class T>
struct is_field_list : std::false_type {};
template <bool R, class... F>
struct is_field_list<field_list<R, F...>> : std::true_type {};

// What members.hpp's `members(...)` returns: `for_type<T>()` makes the list, once T is whole.
template <class L>
concept all_members = requires { typename L::describes_all_members; };

template <class T>
struct is_optional : std::false_type {};
template <class T>
struct is_optional<std::optional<T>> : std::true_type {};

template <class T>
struct is_bounded : std::false_type {};
template <class T, std::size_t N>
struct is_bounded<bounded<T, N>> : std::true_type {};

// A json::bounded<char, N>: text, not an array.
template <class T>
struct is_text_type : std::false_type {};
template <std::size_t N>
struct is_text_type<bounded<char, N>> : std::true_type {};

template <class T>
struct is_view_array : std::false_type {};
template <class T>
struct is_view_array<std::span<const T>> : std::true_type {};

template <class T>
struct is_out_array : is_view_array<T> {};
template <class T, std::size_t N>
struct is_out_array<std::array<T, N>> : std::true_type {};

// An integer member: any integral type of up to 64 bits but bool and the character types.
template <class T>
concept integer_member = number<T>;

// A description: what `fields(...)` or `members(...)` returns.
template <class L>
concept description = is_field_list<L>::value || all_members<L>;

template <class T>
concept has_json_member =
    requires { T::json; } && description<std::remove_cvref_t<decltype(T::json)>>;
template <class T>
concept has_json_function = requires {
  { json_fields(type_t<T>{}) };
  requires description<decltype(json_fields(type_t<T>{}))>;
};

// A name the writer can write and the reader match as they are: not empty, printable
// ASCII but `"` and `\`.
consteval bool plain_name(std::string_view name) {
  if (name.empty())
    return false;
  for (const char c : name)
    if (c < 0x20 || c > 0x7e || c == '"' || c == '\\')
      return false;
  return true;
}

// Not constexpr: called while building a list, it makes the call not a constant
// expression, and the compiler's note names this function and its message.
inline void fields_refused(const char* why) { (void)why; }

template <class C, class M>
consteval field<C, M> make_field(std::string_view name, M C::* member) {
  return {name, member};
}
template <class C, class M>
consteval worded_field<C, M> make_field(std::string_view name, member_word<C, M> word) {
  return {name, word.member, word.keeps_default, word.limit, word.null_when_empty};
}

// Whether two described members are one member of one type: two member pointers of one type
// that are equal (members of different types are different members).
template <class F, class G>
constexpr bool same_member(const F& a, const G& b) {
  if constexpr (std::same_as<decltype(a.member), decltype(b.member)>)
    return a.member == b.member;
  else
    return false;
}

// Whether a list of fields names one member twice (under two names): the first against
// each later one, then the rest the same way.
constexpr bool repeats_member() { return false; }
template <class F, class... Rest>
constexpr bool repeats_member(const F& first, const Rest&... rest) {
  return (same_member(first, rest) || ...) || repeats_member(rest...);
}

template <class Tuple, std::size_t... I>
consteval auto pair_up(const Tuple& args, std::index_sequence<I...>) {
  return std::tuple{
      make_field(std::string_view(std::get<2 * I>(args)), std::get<2 * I + 1>(args))...};
}

// The member of `object` that `f` describes: by its pointer, or as `f` finds it itself.
template <class F, class T>
constexpr auto& member_of(const F& f, T& object) noexcept {
  if constexpr (requires { f.member; })
    return object.*(f.member);
  else
    return f.in(object);
}

} // namespace detail

// A described type: it has a `json` static member holding a `fields(...)` or a
// `members(...)`, or a `json_fields(type_t<T>)` in its namespace that returns one of the two.
template <class T>
concept described = detail::has_json_member<T> || detail::has_json_function<T>;

// T's description: its member's, else its function's.
template <described T>
consteval auto description_of() {
  constexpr auto list = [] {
    if constexpr (detail::has_json_member<T>)
      return T::json;
    else
      return json_fields(type_t<T>{});
  }();
  if constexpr (detail::all_members<std::remove_cvref_t<decltype(list)>>)
    return list.template for_type<T>();
  else
    return list;
}

// The list for a type: name, member pointer, name, member pointer, ..., and optionally
// `refuse_unknown` last. Names and member pointers are checked (the header comment).
// `fields()` describes a type with no members: an empty object.
template <class... A>
consteval auto fields(const A&... args) {
  // The last argument's type; `int` (never refuse_unknown_t) when there is none.
  constexpr std::size_t last = sizeof...(A) > 0 ? sizeof...(A) - 1 : 0;
  constexpr bool refuse =
      std::same_as<std::remove_cvref_t<std::tuple_element_t<last, std::tuple<A..., int>>>,
                   refuse_unknown_t>;
  constexpr std::size_t count = sizeof...(A) - (refuse ? 1 : 0);
  static_assert(count % 2 == 0, "json::fields: a name and a member pointer for each member");
  const auto args_tuple = std::tuple<const A&...>(args...);
  auto items = detail::pair_up(args_tuple, std::make_index_sequence<count / 2>{});
  std::apply(
      [](const auto&... f) {
        const std::string_view names[] = {f.name..., {}};
        for (std::size_t i = 0; i < count / 2; ++i) {
          if (!detail::plain_name(names[i]))
            detail::fields_refused("json::fields: a name is not empty and is printable ASCII "
                                   "without '\"' or '\\'");
          for (std::size_t j = 0; j < i; ++j)
            if (names[i] == names[j])
              detail::fields_refused("json::fields: two members with one name");
        }
        if (detail::repeats_member(f...))
          detail::fields_refused("json::fields: one member under two names");
      },
      items);
  return std::apply(
      [](const auto&... f) {
        return field_list<refuse, std::remove_cvref_t<decltype(f)>...>{{f...}};
      },
      items);
}

} // namespace vtr::json
