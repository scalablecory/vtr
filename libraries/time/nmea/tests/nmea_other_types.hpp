// What the writer refuses as a field, for nmea_writer's test (-std=c++23) and nmea_gnu_test
// (the compiler's extensions on): the standard library's traits count __int128 among the
// integers or not, by that option and by the library, and the answer must not depend on them.
// NMEA_SUITE names the including test.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/nmea/writer.hpp>
#include <vtr/testing/testing.hpp>

namespace other_types {
template <class T>
concept writable = requires(vtr::nmea::writer& w, T v) { w.field(v); };

enum quality : std::uint8_t {};
} // namespace other_types

TEST_CASE(NMEA_SUITE ": what would become a character is no field") {
  using namespace other_types;
  CHECK(writable<std::int8_t>);
  CHECK(writable<std::int64_t>);
  CHECK(writable<std::uint64_t>);
  CHECK(writable<char>);
  CHECK(writable<const char*>);
  CHECK(writable<std::string>);
  CHECK(writable<std::string_view>);
  CHECK(writable<vtr::nmea::decimal>);
  CHECK(!writable<bool>);
  CHECK(!writable<double>);
  CHECK(!writable<float>);
  CHECK(!writable<quality>);
#if defined(__SIZEOF_INT128__)
  __extension__ using i128 = __int128;
  __extension__ using u128 = unsigned __int128;
  CHECK(!writable<i128>);
  CHECK(!writable<u128>);
#endif
#if defined(__clang__)
  __extension__ using wide_bits = _BitInt(100);
  CHECK(!writable<wide_bits>);
#endif
}
