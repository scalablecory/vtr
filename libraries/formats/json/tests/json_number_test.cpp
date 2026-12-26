// JSON numbers: RFC 8259 6's grammar checked before `charconv` converts the value, and
// each refusal's code. The conversions themselves are `charconv_test`'s.
#include <cstdint>
#include <limits>
#include <string_view>
#include <vtr/json/number.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::json;

TEST_CASE("json number: integers convert exactly at their type's limits") {
  CHECK_EQ(*to_integer<std::int64_t>("-9223372036854775808"),
           std::numeric_limits<std::int64_t>::min());
  CHECK_EQ(*to_integer<std::uint64_t>("18446744073709551615"),
           std::numeric_limits<std::uint64_t>::max());
  CHECK_EQ(*to_integer<int>("-0"), 0);
  CHECK_EQ(*to_integer<unsigned>("-0"), 0u);         // JSON's negative zero is zero for any type
  static_assert(*to_integer<int>("12345") == 12345); // usable in constant evaluation
}

TEST_CASE("json number: an integer outside its type is out_of_range") {
  CHECK_EQ(to_integer<std::int8_t>("128").error(), error::out_of_range);
  CHECK_EQ(to_integer<unsigned>("-1").error(), error::out_of_range);
  CHECK_EQ(to_integer<std::int64_t>("-123123123123123123123123123123").error(),
           error::out_of_range); // JSONTestSuite i_number_too_big_neg_int
}

TEST_CASE("json number: a fraction or exponent is not_integer; bad grammar is invalid_number") {
  CHECK_EQ(to_integer<int>("1.0").error(), error::not_integer);
  CHECK_EQ(to_integer<int>("1e2").error(), error::not_integer);
  CHECK_EQ(to_integer<int>("-0.5").error(), error::not_integer);
  // "01", "1." and ".5" are numbers to charconv, not to RFC 8259.
  for (const char* bad : {"", "-", "01", "-01", "+1", "1.", ".5", "1e", "1e+", "0x10", "1 ", " 1",
                          "1a", "Infinity", "NaN", "--1"}) {
    CHECK_EQ(to_integer<int>(bad).error(), error::invalid_number);
    CHECK_EQ(to_integer<unsigned>(bad).error(), error::invalid_number);
    CHECK_EQ(to_double(bad).error(), error::invalid_number);
  }
}

TEST_CASE("json number: doubles read correctly rounded, and past the largest are out_of_range") {
  CHECK_EQ(*to_double("0.1"), 0.1);
  CHECK_EQ(*to_double("-1.5e-3"), -1.5e-3);
  CHECK_EQ(to_double("1e309").error(), error::out_of_range);
  CHECK_EQ(to_double("-1e+9999").error(), error::out_of_range); // i_number_neg_int_huge_exp
}

TEST_CASE("json number: each error maps to one errc and describes itself") {
  CHECK(to_errc(error::invalid_number) == vtr::errc::malformed);
  CHECK(to_errc(error::out_of_range) == vtr::errc::out_of_range);
  CHECK(to_errc(error::not_integer) == vtr::errc::out_of_range);
  CHECK(to_errc(error::overflow) == vtr::errc::no_buffer_space);
  CHECK(to_errc(error::not_finite) == vtr::errc::invalid_argument);
  CHECK(to_errc(error::missing_member) == vtr::errc::malformed);
  CHECK(to_errc(error::too_long) == vtr::errc::malformed);
  CHECK(to_errc(error::unknown_name) == vtr::errc::malformed);
  CHECK(to_errc(error::unnamed_value) == vtr::errc::invalid_argument);
  CHECK_EQ(std::string_view(domain_of(error::too_deep).name), "json");
  constexpr int last = static_cast<int>(error::unnamed_value);
  for (int e = 1; e <= last; ++e)
    CHECK(std::string_view(describe(static_cast<error>(e))) != "unknown");
  CHECK_EQ(std::string_view(describe(static_cast<error>(0))), "unknown");
  CHECK_EQ(std::string_view(describe(static_cast<error>(last + 1))), "unknown");
}
