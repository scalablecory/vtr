// Which values of an enum have a name, read when compiled from how the compiler spells them:
// `png::error::cut_short` for one that has, `(png::error)3` for one that has not (GCC and
// Clang). For failure.hpp, which refuses an error without a text.
//
// Only the 256 values from 0 on are looked at, for an enum of 8 bits all of them. Nothing of
// it is left in the program.
#pragma once

#include <cstddef>
#include <string_view>
#include <type_traits>
#include <utility>

namespace vtr::core_detail {

inline constexpr std::size_t values_looked_at = 256;

// It returns a pointer, since GCC says after the values what a `std::string_view` stands for.
template <class E, E... Values>
consteval const char* spelled() {
  return __PRETTY_FUNCTION__;
}

// The value whose lowest bits are `n`: 253 is -3 in a signed enum of 8 bits.
template <class E>
constexpr E value_from(std::size_t n) noexcept {
  return static_cast<E>(static_cast<std::underlying_type_t<E>>(n));
}
struct named_values {
  bool named[values_looked_at]{}; // by the value
};
constexpr bool in_a_name(char c) noexcept {
  return c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (static_cast<unsigned char>(c) & 0x80u) != 0;
}
// Goes through the spelling from its end, a value at a time. Its last word is a name, or else
// a number or (Clang, for an enum of 8 bits) a character in quotes.
template <class E, std::size_t... I>
consteval named_values find_named(std::index_sequence<I...>) {
  std::string_view values = spelled<E, value_from<E>(I)...>();
  values = values.substr(0, values.find_last_not_of("]}>") + 1);
  named_values out;
  for (std::size_t i = values_looked_at; i-- > 0;) {
    std::size_t word = values.size();
    while (in_a_name(values[word - 1]))
      --word;
    out.named[i] = word < values.size() && !(values[word] >= '0' && values[word] <= '9');
    if (i != 0)
      values = values.substr(0, values.rfind(", "));
  }
  return out;
}
template <class E>
inline constexpr named_values named_values_of =
    find_named<E>(std::make_index_sequence<values_looked_at>{});

} // namespace vtr::core_detail
