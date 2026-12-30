// The texts that hold their own characters: `digits`, `hex`, `fixed` and `shortest`. Each is
// compared with what the buffer functions write, and those with libstdc++'s in their own
// tests; here the subject is the object, its limits and what is no number.
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <vtr/charconv/floating.hpp>
#include <vtr/charconv/hex.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace cc = vtr::charconv;
using vtr::testing::panics;

namespace {

constexpr double infinity = std::numeric_limits<double>::infinity();

// The characters by each way to them: the C string must end where the view does.
template <std::size_t N>
std::string all_of(const cc::text<N>& text) {
  const std::string_view view = text;
  if (std::strlen(text.c_str()) != text.size() || view != text.view() || view != text.c_str())
    return "(the ways to the characters differ)";
  return std::string(view);
}

template <class T>
concept takes_digits = requires(T value) { cc::digits(value); };
template <class T>
concept takes_hex = requires(T value) { cc::hex(value); };

} // namespace

TEST_CASE("digits writes a number with as many zeros in front as asked") {
  CHECK_EQ(all_of(cc::digits(7)), "7");
  CHECK_EQ(all_of(cc::digits(7u, 2)), "07");
  CHECK_EQ(all_of(cc::digits(-7, 3)), "-007");
  CHECK_EQ(all_of(cc::digits(1234, 2)), "1234");
  CHECK_EQ(all_of(cc::digits(std::uint8_t{0})), "0");
}

TEST_CASE("a text goes into a stream, with the stream's width") {
  std::ostringstream out;
  out << "sum:" << std::setw(6) << cc::fixed(19.75, 1) << '|' << cc::digits(7, 2);
  CHECK_EQ(out.str(), "sum:  19.8|07");
}

TEST_CASE("digits has room for every value with every count") {
  CHECK_EQ(all_of(cc::digits(std::numeric_limits<std::int64_t>::min(), 20)),
           "-09223372036854775808");
  CHECK_EQ(all_of(cc::digits(std::numeric_limits<std::uint64_t>::max(), 20)),
           "18446744073709551615");
  CHECK_EQ(all_of(cc::digits(std::int8_t{-128}, 20)), "-00000000000000000128");
}

TEST_CASE("hex writes lower case with as many zeros in front as asked") {
  CHECK_EQ(all_of(cc::hex(0xabu)), "ab");
  CHECK_EQ(all_of(cc::hex(std::uint8_t{10}, 4)), "000a");
  CHECK_EQ(all_of(cc::hex(~std::uint64_t{0}, 1)), "ffffffffffffffff");
  CHECK_EQ(all_of(cc::hex(std::uint16_t{1}, 16)), "0000000000000001");
}

TEST_CASE("a count of digits may be known only at run time") {
  volatile int first = 1; // the compiler does not know the counts
  for (int count = first; count <= cc::max_digits; ++count)
    CHECK_EQ(cc::digits(5, count).size(), static_cast<std::size_t>(count));
  for (int count = first; count <= cc::max_hex_digits; ++count)
    CHECK_EQ(cc::hex(5u, count).size(), static_cast<std::size_t>(count));
  for (int count = first; count <= cc::max_places; ++count)
    CHECK_EQ(cc::fixed(5, count).size(), static_cast<std::size_t>(count) + 2);
}

TEST_CASE("a count of digits outside its range panics") {
  void (*volatile digits)(int) = [](int count) { (void)cc::digits(5, count); };
  void (*volatile hex)(int) = [](int count) { (void)cc::hex(5u, count); };
  void (*volatile fixed)(int) = [](int count) { (void)cc::fixed(5, count); };
  CHECK(panics([&] { digits(0); }));
  CHECK(panics([&] { digits(cc::max_digits + 1); }));
  CHECK(panics([&] { hex(0); }));
  CHECK(panics([&] { hex(cc::max_hex_digits + 1); }));
  CHECK(panics([&] { fixed(-1); }));
  CHECK(panics([&] { fixed(cc::max_places + 1); }));
}

TEST_CASE("digits and hex are constants where their value is one") {
  static constexpr auto seven = cc::digits(7, 2);
  static_assert(seven.view() == "07");
  static_assert(seven == "07" && seven == cc::digits(7u + 0, 2).view());
  static_assert(cc::hex(255u, 4).view() == "00ff");
  CHECK_EQ(all_of(seven), "07");
}

TEST_CASE("digits refuses what is no whole number, and hex a number with a sign") {
  CHECK(takes_digits<int>);
  CHECK(!takes_digits<double>);
  CHECK(!takes_digits<bool>);
  CHECK(!takes_digits<char>);
  CHECK(takes_hex<unsigned>);
  CHECK(!takes_hex<int>);
}

TEST_CASE("fixed writes so many digits after the point") {
  CHECK_EQ(all_of(cc::fixed(19.75, 2)), "19.75");
  CHECK_EQ(all_of(cc::fixed(2.0 / 3, 3)), "0.667");
  CHECK_EQ(all_of(cc::fixed(1234.5, 0)), "1234");
  CHECK_EQ(all_of(cc::fixed(-0.001, 2)), "-0.00");
}

TEST_CASE("fixed has an exponent from 1e17 on and not before") {
  const double last = std::nextafter(1e17, 0); // with 15 digits it would be 1e+17
  CHECK_EQ(all_of(cc::fixed(last, 0)), "99999999999999984");
  CHECK_EQ(all_of(cc::fixed(-last, 0)), "-99999999999999984");
  CHECK_EQ(all_of(cc::fixed(-last, 17)), "-99999999999999984.00000000000000000");
  for (const int places : {0, 2, 17}) {
    CHECK_EQ(all_of(cc::fixed(1e17, places)), "1e+17");
    CHECK_EQ(all_of(cc::fixed(-1e17, places)), "-1e+17");
  }
}

TEST_CASE("fixed rounds a large number to 15 digits, without zeros at the end") {
  CHECK_EQ(all_of(cc::fixed(123456789012345678.0, 2)), "1.23456789012346e+17");
  CHECK_EQ(all_of(cc::fixed(-1.5e99, 2)), "-1.5e+99");
  CHECK_EQ(all_of(cc::fixed(1e100, 2)), "1e+100");
  CHECK_EQ(all_of(cc::fixed(9.999999999999999e22, 0)), "1e+23"); // a carry through them all
  CHECK_EQ(all_of(cc::fixed(-9.999999999999999e99, 0)), "-1e+100");
  CHECK_EQ(all_of(cc::fixed(1.7976931348623157e308, 0)), "1.79769313486232e+308");
  CHECK_EQ(all_of(cc::fixed(-1.7976931348623157e308, 17)), "-1.79769313486232e+308");
}

TEST_CASE("fixed writes large numbers as printf's %.15g does") {
  int bad = 0;
  std::uint64_t state = 7;
  for (int i = 0; i < 50'000; ++i) {
    state = state * 6364136223846793005u + 1442695040888963407u;
    const std::uint64_t exponent = 1080 + (state >> 40) % 967; // from 2^57 to the largest
    const auto value = std::bit_cast<double>(exponent << 52 | state >> 12);
    char reference[40];
    std::snprintf(reference, sizeof reference, "%.15g", value);
    bad += cc::fixed(value, 2) == reference ? 0 : 1;
  }
  CHECK_EQ(bad, 0);
}

TEST_CASE("shortest writes a double and a float in their own digits") {
  CHECK_EQ(all_of(cc::shortest(0.1)), "0.1");
  CHECK_EQ(all_of(cc::shortest(0.1f)), "0.1");
  CHECK_EQ(all_of(cc::shortest(static_cast<double>(0.1f))), "0.10000000149011612");
  CHECK_EQ(all_of(cc::shortest(-1.7976931348623157e308)), "-1.7976931348623157e+308");
  CHECK_EQ(all_of(cc::shortest(-1.17549435e-38f)), "-1.1754944e-38");
  CHECK_EQ(all_of(cc::shortest(-0.0)), "-0");
}

TEST_CASE("what is no finite number is a word") {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  for (const double value : {nan, -nan}) {
    CHECK_EQ(all_of(cc::fixed(value, 2)), "nan");
    CHECK_EQ(all_of(cc::shortest(value)), "nan");
    CHECK_EQ(all_of(cc::shortest(static_cast<float>(value))), "nan");
  }
  CHECK_EQ(all_of(cc::fixed(infinity, 2)), "inf");
  CHECK_EQ(all_of(cc::fixed(-infinity, 2)), "-inf");
  CHECK_EQ(all_of(cc::shortest(infinity)), "inf");
  CHECK_EQ(all_of(cc::shortest(-infinity)), "-inf");
  CHECK_EQ(all_of(cc::shortest(-std::numeric_limits<float>::infinity())), "-inf");
}

TEST_CASE("a text compares, copies and takes characters from another library") {
  const cc::text<3> abc([](std::span<char, 3> out) {
    out[0] = 'a';
    return std::size_t{1};
  });
  cc::text<3> copy = abc;
  CHECK(copy == abc);
  CHECK(copy == "a");
  CHECK(!(copy == "ab"));
  CHECK(cc::digits(5u) == cc::hex(5u)); // of another size
  CHECK(cc::digits(16u) != cc::hex(16u));
  copy = cc::text<3>([](std::span<char, 3> out) {
    std::memcpy(out.data(), "xyz", 3);
    return std::size_t{3};
  });
  CHECK_EQ(all_of(copy), "xyz");
  CHECK_EQ(cc::text<3>::capacity, std::size_t{3});
  CHECK_EQ(all_of(cc::text<3>([](std::span<char, 3>) { return std::size_t{0}; })), "");
  CHECK_EQ(all_of(cc::text<3>()), "");
}
