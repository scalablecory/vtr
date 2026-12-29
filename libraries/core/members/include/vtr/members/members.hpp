// The members of a plain struct, found by the compiler: how many, their names, their types and
// each of them in an object. For a library that takes a program's own struct and no list of its
// members beside it, as `json` and `postgres` do.
//
//   struct settings { int workers = 4; bool verbose = false; };
//   static_assert(members::count_of<settings> == 2);
//   static_assert(members::name_of<settings, 0> == "workers");
//   std::get<1>(members::tie_members<2>(mine)) = true; // mine.verbose
//
// The struct has no base, no constructor, no private member, no array written with brackets
// (a `std::array` is no such) and at most 32 members. `fault_of` says which of these is not so;
// a library asserts on it with a message of its own, which knows what its user can do instead.
// Everything else here is for a struct without a fault. A member that is a reference does not
// compile either, but in the compiler's words.
//
// The names are read from the text that the compiler gives for a function's signature: GCC's
// and Clang's forms are known, and another one does not compile. A name is as the source has
// it, so it need not be ASCII. All is done while compiling; a program holds the names that it
// uses, and nothing else.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/members/detail/tie_members.hpp>

namespace vtr::members {

// The most members that a struct may have here.
inline constexpr std::size_t most_members = 32;

namespace detail {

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

} // namespace detail

// How many members `T` has; one more than `most_members` when there are more than that.
template <class T>
inline constexpr std::size_t count_of = detail::count_members<T>();

namespace detail {

template <class T>
consteval bool has_bracket_array() {
  bool found = false;
  [&]<std::size_t... I>(std::index_sequence<I...>) {
    ((takes_around<T>(std::make_index_sequence<I>{},
                      std::make_index_sequence<count_of<T> - I - 1>{})
          ? void()
          : static_cast<void>(found = true)),
     ...);
  }(std::make_index_sequence<count_of<T>>{});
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
  return address<decltype(&std::get<I>(tie_members<count_of<T>>(nowhere<T>.value)))>{
      &std::get<I>(tie_members<count_of<T>>(nowhere<T>.value))};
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
              "vtr::members: this compiler writes a signature in a form that is not known here; "
              "name the members by hand, as json::fields does");

} // namespace detail

// Why the members of a struct cannot be found.
enum class fault : std::uint8_t {
  none,
  not_plain,     // it has a constructor, or a member that is not public, or it is no struct
  has_base,      // its members would be the base's too
  too_many,      // more than `most_members`
  bracket_array, // one is an array written with brackets, or cannot be made from {}
};

// What is wrong with `T`, the first of the list above that is so.
template <class T>
consteval fault fault_of() {
  if constexpr (!std::is_aggregate_v<T>)
    return fault::not_plain;
  else if constexpr (requires { T{detail::any_base<T>{}}; })
    return fault::has_base;
  else if constexpr (count_of<T> > most_members)
    return fault::too_many;
  else if constexpr (detail::has_bracket_array<T>())
    return fault::bracket_array;
  else
    return fault::none;
}

// The name of the `I`th member of `T`, from 0 in the order in which they are declared.
template <class T, std::size_t I>
inline constexpr std::string_view name_of{detail::kept_name<T, I>.data(),
                                          detail::kept_name<T, I>.size()};

// The type of the `I`th member of `T`.
template <class T, std::size_t I>
using type_of =
    std::remove_reference_t<decltype(std::get<I>(tie_members<count_of<T>>(std::declval<T&>())))>;

// Whether the member that `pointer` names is the `I`th.
template <std::size_t I, class T, class M>
consteval bool is_member_at(M T::* pointer) {
  using at = std::remove_cvref_t<decltype(*detail::address_of_member<T, I>().at)>;
  if constexpr (std::same_as<at, M>)
    return &(detail::nowhere<T>.value.*pointer) == detail::address_of_member<T, I>().at;
  else
    return false;
}
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

} // namespace vtr::members
