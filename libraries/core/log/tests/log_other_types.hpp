// What a message refuses as a field, for log_test (-std=c++23) and log_gnu_test (the
// compiler's extensions on): the standard library's traits count __int128 among the integers
// or not, by that option and by the library, and the answer must not depend on them.
// LOG_SUITE names the including test.
#pragma once

#include <chrono>
#include <cstdint>
#include <type_traits>
#include <vtr/log/message.hpp>
#include <vtr/testing/testing.hpp>

namespace other_types {
template <class T>
concept accepted = vtr::log::field_arg<T>;
enum counter : std::uint64_t {};
} // namespace other_types

TEST_CASE(LOG_SUITE ": a 128-bit integer is no field") {
  using namespace other_types;
  CHECK(accepted<std::int64_t>);
  CHECK(accepted<const std::uint64_t&>);
  CHECK(accepted<bool>);
  CHECK(accepted<char>);
  CHECK(accepted<std::chrono::nanoseconds::rep>);
  CHECK(accepted<std::underlying_type_t<counter>>);
  CHECK(accepted<const char (&)[4]>);
  CHECK(!accepted<counter>); // pass its number
#if defined(__SIZEOF_INT128__)
  __extension__ using i128 = __int128;
  __extension__ using u128 = unsigned __int128;
  CHECK(!accepted<i128>);
  CHECK(!accepted<const u128&>);
#endif
#if defined(__clang__)
  __extension__ using wide_bits = _BitInt(100);
  CHECK(!accepted<wide_bits>);
#endif
}
