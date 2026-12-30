// Joins a piece of HTML (page_piece.hpp) and the struct that is given with it, and has the
// compiler say what does not fit. Used while compiling alone, but for a piece's text.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/charconv/integer.hpp>
#include <vtr/members/members.hpp>
#include <vtr/web/detail/page_piece.hpp>

namespace vtr::web::detail {

template <fixed_string Html>
inline constexpr auto page_read = page_reader<sizeof Html.text>::read(Html);

// All that a program keeps of a piece.
template <fixed_string Html>
inline constexpr auto page_text = [] {
  std::array<char, page_read<Html>.size> out{};
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = page_read<Html>.text[i];
  return out;
}();
// The literal before value `i`, or behind the last one.
template <fixed_string Html>
constexpr std::string_view page_literal(std::size_t i) noexcept {
  const auto& part = page_read<Html>.parts[i];
  return {page_text<Html>.data() + part.from, part.size};
}

template <class T>
inline constexpr bool is_page_word = std::is_convertible_v<const T&, std::string_view> ||
                                     charconv::integer<T> || std::same_as<T, char>;

// Whether a T can stand at a place.
template <class T>
constexpr page_fault fault_at(page_place place) noexcept {
  const bool is_attribute = place == page_place::boolean;
  if (std::same_as<T, bool>)
    return is_attribute || place == page_place::truth ? page_fault::none : page_fault::bool_here;
  if (is_attribute)
    return page_fault::no_bool;
  if (std::is_floating_point_v<T>)
    return page_fault::fraction;
  return is_page_word<T> ? page_fault::none : page_fault::type;
}

// Which member of T each {name} of a piece is, or the first that cannot be one.
template <fixed_string Html, class T>
struct page_values {
  struct found {
    std::array<std::size_t, page_read<Html>.count> member{};
    page_fault fault = page_fault::none;
    std::size_t at = 0; // the value at fault
  };
  static constexpr std::string_view name_at(std::size_t i) noexcept {
    const auto& part = page_read<Html>.parts[i];
    return Html.view().substr(part.name_at, part.name_size);
  }
  template <std::size_t... I>
  static constexpr found find(std::index_sequence<I...>) noexcept {
    found out;
    for (std::size_t i = 0; i < page_read<Html>.count && out.fault == page_fault::none; ++i) {
      out.at = i;
      out.fault = page_fault::unknown_name;
      ((members::name_of<T, I> == name_at(i)
            ? static_cast<void>((out.member[i] = I,
                                 out.fault = fault_at<std::remove_cv_t<members::type_of<T, I>>>(
                                     page_read<Html>.parts[i].place)))
            : void()),
       ...);
    }
    return out;
  }
  static constexpr found all = find(std::make_index_sequence<members::count_of<T>>{});

  static constexpr page_message why() noexcept {
    page_message names;
    if (all.fault == page_fault::unknown_name)
      [&]<std::size_t... I>(std::index_sequence<I...>) {
        ((names.add(I == 0 ? "" : ", "), names.add(members::name_of<T, I>)), ...);
      }(std::make_index_sequence<members::count_of<T>>{});
    const auto& part = page_read<Html>.parts[all.at];
    return message_of(all.fault, Html.view(), part.name_at, part.name_size,
                      {names.data(), names.size()});
  }
};

// A message that is made while compiling is a C++26 feature, which both compilers have in C++23
// with a warning.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wc++26-extensions"
template <fixed_string Html>
consteval bool is_page_piece() {
  constexpr const auto& piece = page_read<Html>;
  static_assert(piece.fault == page_fault::none,
                message_of(piece.fault, Html.view(), piece.fault_at, piece.fault_size));
  return piece.fault == page_fault::none;
}
template <fixed_string Html>
consteval bool needs_no_values() {
  constexpr const auto& piece = page_read<Html>;
  static_assert(piece.count == 0, message_of(page_fault::no_values, Html.view(),
                                             piece.parts[0].name_at, piece.parts[0].name_size));
  return piece.count == 0;
}
template <fixed_string Html, class T>
consteval bool takes_values_of() {
  constexpr members::fault wrong = members::fault_of<T>();
  static_assert(wrong != members::fault::not_plain,
                "web::page: values are given as a plain struct, whose members the names are: "
                "struct row { int id; std::string_view text; }");
  static_assert(wrong != members::fault::has_base, "web::page: the struct has a base");
  static_assert(wrong != members::fault::too_many, "web::page: more than 32 members");
  static_assert(wrong != members::fault::bracket_array,
                "web::page: a member is a reference, an array written with brackets, or of a type "
                "that is not made from {}. A text of somebody else's is a std::string_view");
  constexpr bool has_names = page_read<Html>.count != 0;
  static_assert(has_names, message_of(page_fault::no_names, Html.view(), 0, 0));
  if constexpr (has_names && wrong == members::fault::none) {
    using values = page_values<Html, T>;
    static_assert(values::all.fault == page_fault::none, values::why());
    return values::all.fault == page_fault::none;
  }
  return false;
}
#pragma GCC diagnostic pop

} // namespace vtr::web::detail
