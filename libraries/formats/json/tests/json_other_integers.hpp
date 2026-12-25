// What the writer and a described type refuse, for json_writer_test (-std=c++23) and
// json_gnu_test (the compiler's extensions on): the standard library's traits count __int128
// among the integers or not, by that option and by the library, and the answer must not
// depend on them. JSON_SUITE names the including test.
#pragma once

#include <cstdint>
#include <stdfloat>
#include <vtr/json/bind.hpp>
#include <vtr/json/writer.hpp>
#include <vtr/testing/testing.hpp>

namespace other_integers {
template <class T>
concept writable = requires(vtr::json::writer& w, T v) { w.value(v); };
template <class T>
concept member = vtr::json::detail::integer_member<T>;

enum small : std::uint32_t {};
enum large : std::uint64_t {};
enum class scoped : std::uint8_t {};
struct number_like {
  operator double() const { return 1; }
};
} // namespace other_integers

TEST_CASE(JSON_SUITE ": an integer that would be rounded or cut is neither a value nor a member") {
  using namespace other_integers;
  CHECK(writable<std::int8_t>);
  CHECK(writable<std::int64_t>);
  CHECK(writable<std::uint64_t>);
  CHECK(writable<bool>);
  CHECK(writable<float>);
  CHECK(writable<double>);
  CHECK(writable<long double>); // rounded to a double
  CHECK(writable<number_like>);
  CHECK(writable<small>); // a double holds each of its values
  CHECK(!writable<large>);
  CHECK(!writable<scoped>);
  CHECK(!writable<char>);
  CHECK(!writable<char32_t>);
  CHECK(member<std::int64_t>);
  CHECK(member<std::uint64_t>);
  CHECK(!member<large>);
#if defined(__SIZEOF_INT128__)
  __extension__ using i128 = __int128;
  __extension__ using u128 = unsigned __int128;
  CHECK(!writable<i128>);
  CHECK(!writable<u128>);
  CHECK(!member<i128>);
  CHECK(!member<u128>);
#endif
#if defined(__SIZEOF_FLOAT128__)
  __extension__ using f128 = __float128;
  CHECK(!writable<f128>);
#endif
#if defined(__STDCPP_FLOAT128_T__)
  CHECK(!writable<std::float128_t>);
#endif
#if defined(__clang__)
  __extension__ using wide_bits = _BitInt(100);
  CHECK(!writable<wide_bits>);
  CHECK(!member<wide_bits>);
#endif
}
