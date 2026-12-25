// `to_float` and `format_float`. The layout's reference is libstdc++'s `std::to_chars` of a
// float; the values' are texts whose nearest float is known by arithmetic (a tie, and the
// same tie a little over), and the round trip. `charconv_exact_oracle` compares both with
// exact rationals.
#include <bit>
#include <charconv>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/charconv/floating.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::charconv;

namespace {

std::string written(float value) {
  std::vector<char> out(max_float_chars); // exact size: ASan sees a write past it
  const std::size_t n =
      format_float(value, std::span<char, max_float_chars>(out.data(), max_float_chars));
  return {out.data(), n};
}

std::string reference(float value) {
  char out[32];
  return {out, std::to_chars(out, out + sizeof out, value).ptr};
}

// Of the floats with these bits, those that are written unlike std::to_chars or that do
// not read back.
int mismatches(std::uint32_t bits) {
  const auto value = std::bit_cast<float>(bits);
  if (value - value != 0)
    return 0;
  const std::string text = written(value);
  const auto back = to_float(text);
  return text == reference(value) && back && std::bit_cast<std::uint32_t>(*back) == bits ? 0 : 1;
}

} // namespace

TEST_CASE("a float is written with its own digits and not its double's") {
  CHECK_EQ(written(0.1f), "0.1");
  CHECK_EQ(written(-16777216.0f), "-16777216");
  CHECK_EQ(written(3.4028235e38f), "3.4028235e+38");
  CHECK_EQ(written(std::bit_cast<float>(1u)), "1e-45");
  CHECK_EQ(written(0.0f), "0");
  CHECK_EQ(written(-0.0f), "-0");
}

TEST_CASE("floats of every exponent are written as std::to_chars does and read back") {
  int bad = 0;
  for (std::uint32_t bits = 0; bits < 0xffff'f000u; bits += 0xfed) // about a million
    bad += mismatches(bits);
  for (std::uint32_t exponent = 0; exponent < 255; ++exponent) // powers of two and beside
    for (const std::uint32_t beside : {0u, 1u, 0x7f'ffffu})
      bad += mismatches(exponent << 23 | beside);
  CHECK_EQ(bad, 0);
}

TEST_CASE("a text just over the middle of two floats is not rounded twice") {
  // 1 + 2^-24 is the middle between 1 and the next float. With 1e-20 more the text is over
  // it, but its nearest double is the middle itself, which rounds to 1.
  constexpr std::string_view over = "1.00000005960464477540625";
  CHECK_EQ(static_cast<float>(*to_double(over)), 1.0f);
  CHECK_EQ(*to_float(over), std::bit_cast<float>(0x3f80'0001u));
}

TEST_CASE("a tie between two floats goes to the even one") {
  CHECK_EQ(*to_float("1.000000059604644775390625"), 1.0f);
  CHECK_EQ(*to_float("16777217"), 16777216.0f);
  CHECK_EQ(*to_float("16777219"), 16777220.0f);
  CHECK_EQ(*to_float("8388609.5"), 8388610.0f);
  CHECK_EQ(*to_float("8388610.5"), 8388610.0f);
}

TEST_CASE("a float past the ends of its range is refused or zero") {
  CHECK_EQ(*to_float("3.4028235677973366e38"), std::numeric_limits<float>::max());
  const auto large = to_float("3.4028235677973367e38");
  REQUIRE(!large);
  CHECK(large.error() == error::out_of_range);
  CHECK(!to_float("1e39") && !to_float("1e400"));
  CHECK_EQ(*to_float("7.1e-46"), std::bit_cast<float>(1u));
  CHECK_EQ(*to_float("7e-46"), 0.0f);
  CHECK_EQ(std::bit_cast<std::uint32_t>(*to_float("-1e-400")), 0x8000'0000u);
}

TEST_CASE("to_float takes the grammar of to_double") {
  CHECK_EQ(*to_float("-12.25e1"), -122.5f);
  CHECK_EQ(*to_float(".5"), 0.5f);
  for (const std::string_view text : {"", "-", ".", "+1", "1e", "nan", "0x1", "1 ", "1,5"}) {
    const auto value = to_float(text);
    REQUIRE(!value);
    CHECK(value.error() == error::invalid);
  }
}

TEST_CASE("format_float of an infinity or a NaN panics") {
  char out[max_float_chars];
  CHECK(vtr::testing::panics(
      [&] { (void)format_float(std::numeric_limits<float>::infinity(), out); }));
  CHECK(vtr::testing::panics(
      [&] { (void)format_float(std::numeric_limits<float>::quiet_NaN(), out); }));
}
