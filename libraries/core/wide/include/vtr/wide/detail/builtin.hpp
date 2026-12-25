// The built-in integers that convert to UInt and Int, and back with to(). The compiler's 128-bit types are
// named, not left to the standard library's traits: whether std::integral, std::is_signed
// and std::make_unsigned know them depends on the compiler's options and on the library.
#pragma once

#include <concepts>
#include <cstddef>
#include <type_traits>

namespace vtr::wide {
template <std::size_t Bits>
class UInt;
template <std::size_t Bits>
class Int;
} // namespace vtr::wide

namespace vtr::wide::detail {

#if defined(__SIZEOF_INT128__)
__extension__ using compiler_int128 = __int128;
__extension__ using compiler_uint128 = unsigned __int128;
template <class T>
concept builtin_unsigned = std::unsigned_integral<T> || std::same_as<T, compiler_uint128>;
template <class T>
concept builtin_signed = std::signed_integral<T> || std::same_as<T, compiler_int128>;
#else
template <class T>
concept builtin_unsigned = std::unsigned_integral<T>;
template <class T>
concept builtin_signed = std::signed_integral<T>;
#endif
template <class T>
concept builtin_integer = builtin_unsigned<T> || builtin_signed<T>;

// The unsigned type of a signed built-in integer's size.
template <builtin_signed T>
struct unsigned_of : std::make_unsigned<T> {};
#if defined(__SIZEOF_INT128__)
template <>
struct unsigned_of<compiler_int128> {
  using type = compiler_uint128;
};
#endif

// The bits and the sign of what to() can make: the built-in integers but bool, UInt and Int.
template <class T>
struct integer_traits {
  static constexpr bool known = builtin_integer<T> && !std::same_as<T, bool>;
  static constexpr bool has_sign = builtin_signed<T>;
  static constexpr std::size_t bits = sizeof(T) * 8;
};
template <std::size_t Bits>
struct integer_traits<UInt<Bits>> {
  static constexpr bool known = true, has_sign = false;
  static constexpr std::size_t bits = Bits;
};
template <std::size_t Bits>
struct integer_traits<Int<Bits>> {
  static constexpr bool known = true, has_sign = true;
  static constexpr std::size_t bits = Bits;
};
template <class T>
concept any_integer = integer_traits<T>::known;

} // namespace vtr::wide::detail
