// How much memory a stranger's text can take: `most_memory<T>(bytes)`, computed while
// compiling from what T holds (decision 0255 item 9).
//
//   static_assert(json::most_memory<order>(64 * 1024) <= 2 * 1024 * 1024);
//
// The text decides how many elements a list has, but each of them takes at least its
// shortest text: `[0,0,0]` has an int for every two bytes, `[{},{}]` a struct for every
// three, however large, when nothing in it is required. `at_most` around a member and
// `json::bounded` lower the answer.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vtr/json/bind.hpp>

namespace vtr::json {
namespace detail {

constexpr std::size_t add_up(std::size_t a, std::size_t b) noexcept {
  return a > ~std::size_t{0} - b ? ~std::size_t{0} : a + b;
}
constexpr std::size_t multiply(std::size_t a, std::size_t b) noexcept {
  return b != 0 && a > ~std::size_t{0} / b ? ~std::size_t{0} : a * b;
}

// What one element of the list or map M takes of the memory that M asks for.
template <class M>
consteval std::size_t element_size() {
  if constexpr (sorted_map<M>) // a tree's node: three links and a color, then the pair
    return sizeof(typename M::value_type) + 4 * sizeof(void*);
  else if constexpr (growing_list<M> && std::same_as<typename M::value_type, bool>)
    return sizeof(std::size_t); // packed into words
  else
    return sizeof(typename M::value_type);
}
// The fewest bytes of text for one element and the comma or the close behind it.
template <class M>
consteval std::size_t element_text() {
  if constexpr (sorted_map<M>) // "":
    return 3 + shortest_text<typename M::mapped_type>() + 1;
  else
    return shortest_text<std::remove_cv_t<typename M::value_type>>() + 1;
}

// The most memory for an M in `n` bytes of text, if the whole text were spent on what is
// dearest: the members of a struct share the text, a list and its elements do not. One
// element more than fit is made to be refused, in the last list.
template <class M>
constexpr std::size_t by_text(std::size_t n) noexcept {
  if constexpr (growing_text<M>) {
    return multiply(2, n); // one piece, at most twice the characters it is for
  } else if constexpr (std::same_as<M, std::string_view>) {
    return n; // only when it has an escape
  } else if constexpr (is_optional<M>::value) {
    return by_text<typename M::value_type>(n);
  } else if constexpr (is_text<M>) {
    return 0;
  } else if constexpr (is_bounded<M>::value) {
    return by_text<typename M::value_type>(n);
  } else if constexpr (growing_list<M> || is_view_array<M>::value || sorted_map<M>) {
    constexpr std::size_t size = element_size<M>();
    constexpr std::size_t text = element_text<M>();
    const std::size_t own =
        add_up(multiply(n / text, size), (n % text * size + text - 1) / text + size);
    if constexpr (sorted_map<M>) // the name and the value share the text
      return add_up(own, std::max(multiply(2, n), by_text<typename M::mapped_type>(n)));
    else
      return add_up(own, by_text<std::remove_cv_t<typename M::value_type>>(n));
  } else if constexpr (described<M>) {
    return std::apply(
        [&](const auto&... f) {
          std::size_t most = 0;
          ((most =
                std::max(most, by_text<typename std::remove_cvref_t<decltype(f)>::member_type>(n))),
           ...);
          return most;
        },
        description_of<M>().items);
  } else {
    return 0;
  }
}

// The same with the limits that the type states, where they say less.
template <class M>
constexpr std::size_t by_limits(std::size_t n, std::size_t limit) noexcept {
  const std::size_t most = by_text<M>(n);
  if constexpr (growing_text<M>) {
    return limit == no_limit ? most : std::min(most, add_up(limit, 32));
  } else if constexpr (std::same_as<M, std::string_view> || is_text<M>) {
    return most;
  } else if constexpr (is_optional<M>::value) {
    return by_limits<typename M::value_type>(n, limit);
  } else if constexpr (is_bounded<M>::value) {
    return std::min(most, multiply(M::capacity, by_limits<typename M::value_type>(n, no_limit)));
  } else if constexpr (growing_list<M> || is_view_array<M>::value) {
    using E = std::remove_cv_t<typename M::value_type>;
    return limit == no_limit
               ? most
               : std::min(most,
                          multiply(limit, add_up(element_size<M>(), by_limits<E>(n, no_limit))));
  } else if constexpr (sorted_map<M>) {
    using E = typename M::mapped_type;
    return limit == no_limit
               ? most
               : std::min(most, add_up(multiply(2, n),
                                       multiply(limit, add_up(element_size<M>(),
                                                              by_limits<E>(n, no_limit)))));
  } else if constexpr (described<M>) {
    return std::apply(
        [&](const auto&... f) {
          std::size_t all = 0;
          ((all = add_up(all, by_limits<typename std::remove_cvref_t<decltype(f)>::member_type>(
                                  n, f.limit))),
           ...);
          return std::min(most, all);
        },
        description_of<M>().items);
  } else {
    return 0;
  }
}

} // namespace detail

// The most bytes that reading a T from a text of `text_bytes` bytes asks for, all pieces
// together, from the containers' own allocators and from the store: whatever the text is,
// one that is refused included. Not in it: the T itself, the pointer of a refusal, what an
// allocator adds to a piece, and what a member's own default value takes, such as a
// `std::string` with a text of 100 characters: each struct in a list takes that again, and in
// a text of n bytes there are at most n / 3 of them. It is a bound, not a forecast: a usual
// text takes far less.
template <readable T>
[[nodiscard]] constexpr std::size_t most_memory(std::size_t text_bytes) noexcept {
  return detail::by_limits<T>(text_bytes, no_limit);
}

} // namespace vtr::json
