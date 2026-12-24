// The built-in integers that convert to UInt and Int. The compiler's 128-bit types are
// named, not left to the standard library's traits: whether std::integral, std::is_signed
// and std::make_unsigned know them depends on the compiler's options and on the library.
#pragma once

#include <concepts>
#include <type_traits>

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

} // namespace vtr::wide::detail
