// Numbers to and from text: integers exact to 64 bits with range errors, doubles read
// correctly rounded and written shortest. The oracle for doubles is libstdc++'s
// <charconv> (`std::to_chars` shortest) and glibc's `strtod`, both correctly rounded and
// not the code under test; hand-picked cases cover the boundaries random inputs rarely hit.
#include <bit>
#include <cfloat>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/charconv/floating.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::charconv;

namespace {

// SplitMix64: a fixed-seed source of bit patterns.
struct splitmix {
  std::uint64_t state;
  std::uint64_t next() {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15u);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
  }
};

std::string formatted(double v) {
  char buf[max_double_chars];
  const std::size_t n = format_double(v, buf);
  return {buf, n};
}

std::string reference(double v) {
  char buf[64];
  const auto r = std::to_chars(buf, buf + sizeof buf, v);
  return {buf, r.ptr};
}

// glibc's strtod: correctly rounded, signed zero on underflow, infinity on overflow
// (std::from_chars leaves its output untouched on either).
double reference_read(const std::string& s) { return std::strtod(s.c_str(), nullptr); }

bool same_bits(double a, double b) {
  return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}

// to_double's value, or NaN when it failed (no valid JSON number reads as NaN).
double read(std::string_view s) {
  const auto r = to_double(s);
  return r.has_value() ? *r : std::numeric_limits<double>::quiet_NaN();
}

} // namespace

TEST_CASE("integers are exact at every width's limits") {
  CHECK_EQ(*to_integer<std::int64_t>("9223372036854775807"),
           std::numeric_limits<std::int64_t>::max());
  CHECK_EQ(*to_integer<std::int64_t>("-9223372036854775808"),
           std::numeric_limits<std::int64_t>::min());
  CHECK_EQ(*to_integer<std::uint64_t>("18446744073709551615"),
           std::numeric_limits<std::uint64_t>::max());
  CHECK_EQ(*to_integer<std::int8_t>("-128"), std::int8_t{-128});
  CHECK_EQ(*to_integer<std::int8_t>("127"), std::int8_t{127});
  CHECK_EQ(*to_integer<std::uint8_t>("255"), std::uint8_t{255});
  CHECK_EQ(*to_integer<std::uint16_t>("0"), std::uint16_t{0});
  CHECK_EQ(*to_integer<int>("-0"), 0);
  CHECK_EQ(*to_integer<int>("-42"), -42);
  CHECK_EQ(*to_integer<int>("007"), 7); // leading zeros
  CHECK_EQ(*to_integer<std::int8_t>("-0000128"), std::int8_t{-128});
  static_assert(*to_integer<int>("12345") == 12345); // usable in constant evaluation
}

TEST_CASE("an integer outside its type is out_of_range") {
  CHECK_EQ(to_integer<std::int64_t>("9223372036854775808").error(), error::out_of_range);
  CHECK_EQ(to_integer<std::int64_t>("-9223372036854775809").error(), error::out_of_range);
  CHECK_EQ(to_integer<std::uint64_t>("18446744073709551616").error(), error::out_of_range);
  CHECK_EQ(to_integer<std::uint64_t>("99999999999999999999").error(), error::out_of_range);
  CHECK_EQ(to_integer<std::int8_t>("128").error(), error::out_of_range);
  CHECK_EQ(to_integer<std::int8_t>("-129").error(), error::out_of_range);
  CHECK_EQ(to_integer<std::uint8_t>("256").error(), error::out_of_range);
  CHECK_EQ(to_integer<std::int64_t>("-123123123123123123123123123123").error(),
           error::out_of_range);
  CHECK_EQ(to_integer<std::uint64_t>("000000000000000000000018446744073709551615").value_or(0),
           std::numeric_limits<std::uint64_t>::max()); // leading zeros do not count
}

TEST_CASE("a text outside the integer grammar is invalid, even when it is also too large") {
  for (const char* bad : {"", "-", "+1", "1.0", "1e2", "0x10", "1 ", " 1", "1a", "--1", "1-"})
    CHECK_EQ(to_integer<int>(bad).error(), error::invalid);
  CHECK_EQ(to_integer<unsigned>("-1").error(), error::invalid); // no sign for an unsigned type
  CHECK_EQ(to_integer<unsigned>("-0").error(), error::invalid);
  CHECK_EQ(to_integer<std::uint64_t>("99999999999999999999x").error(), error::invalid);
  CHECK_EQ(to_integer<std::int8_t>("1000x").error(), error::invalid);
}

TEST_CASE("a text outside the double grammar is invalid") {
  for (const char* bad :
       {"",   "-",  ".",   "-.",       "+1",  "1e",  "1e+", "e5",    ".e5",   "0x10", "1 ",
        " 1", "1a", "inf", "Infinity", "NaN", "nan", "--1", "1.2.3", "1e5.0", "1ee5"})
    CHECK_EQ(to_double(bad).error(), error::invalid);
  CHECK(same_bits(read("1."), 1.0)); // a point with digits on one side only
  CHECK(same_bits(read(".5"), 0.5));
  CHECK(same_bits(read("-.5e1"), -5.0));
  CHECK(same_bits(read("007.25"), 7.25)); // leading zeros
  CHECK(same_bits(read("1E+2"), 100.0));
}

TEST_CASE("doubles at the boundaries read correctly rounded") {
  CHECK(same_bits(read("0"), 0.0));
  CHECK(same_bits(read("-0"), -0.0));
  CHECK(same_bits(read("-0.0e-30"), -0.0));
  CHECK(same_bits(read("0e99999999999"), 0.0));
  CHECK(same_bits(read("1.5"), 1.5));
  CHECK(same_bits(read("0.1"), 0.1));
  CHECK(same_bits(read("1E22"), 1e22));
  CHECK(same_bits(read("1e23"), 1e23));
  CHECK(same_bits(read("4.9e-324"), 4.9e-324));
  CHECK(same_bits(read("2.4703282292062327e-324"), 0.0)); // under half the least subnormal
  CHECK(same_bits(read("2.4703282292062328e-324"), 4.9e-324));
  CHECK(same_bits(read("2.2250738585072011e-308"), 2.2250738585072011e-308));
  CHECK(same_bits(read("2.2250738585072012e-308"), 2.2250738585072012e-308));
  CHECK(same_bits(read("1.7976931348623157e308"), std::numeric_limits<double>::max()));
  CHECK(same_bits(read("1.7976931348623158e308"), std::numeric_limits<double>::max()));
  CHECK(same_bits(read("123e-10000000"), 0.0));                   // i_number_real_underflow
  CHECK(same_bits(read("123.456e-789"), 0.0));                    // i_number_double_huge_neg_exp
  CHECK(same_bits(read("9007199254740993"), 9007199254740992.0)); // a tie goes to even
  CHECK(same_bits(read("9007199254740995"), 9007199254740996.0));
  CHECK(same_bits(read("9007199254740993.0000000000000000000000000000001"), 9007199254740994.0));
  // Ties that need all of their digits: 1 + 2^-53, to the even one below, and 1 + 3 * 2^-53.
  CHECK(same_bits(read("1.00000000000000011102230246251565404236316680908203125"), 1.0));
  CHECK(same_bits(read("1.00000000000000033306690738754696212708950042724609375"),
                  1.0 + 2 * std::numeric_limits<double>::epsilon()));
  // A tie decided by a digit past the 800 the decimal keeps.
  std::string tie = "9007199254740993.";
  tie.append(900, '0');
  CHECK(same_bits(read(tie), 9007199254740992.0));
  tie += "1";
  CHECK(same_bits(read(tie), 9007199254740994.0));
}

// The powers of ten at both ends of where a tie with 19 digits or fewer can be: 5^4 divides
// one, and 5^23 is one.
TEST_CASE("a tie of at most 19 digits reads as the even double") {
  CHECK(same_bits(read("4503599627370496.5"), 4503599627370496.0));
  CHECK(same_bits(read("4503599627370497.5"), 4503599627370498.0));
  CHECK(same_bits(read("562949953421312.0625"), 562949953421312.0));
  CHECK(same_bits(read("562949953421312.1875"), 562949953421312.25));
  CHECK(same_bits(read("5629499534213120625e-4"), 562949953421312.0));
  CHECK(same_bits(read("5629499534213120626e-4"), 562949953421312.125));
  CHECK(same_bits(read("1e23"), std::bit_cast<double>(std::uint64_t{0x44b52d02c7e14af6})));
  CHECK(same_bits(read("1000000000000000000e5"), read("1e23")));
}

TEST_CASE("a double past the largest finite is out_of_range") {
  CHECK_EQ(to_double("1.7976931348623159e308").error(), error::out_of_range);
  CHECK_EQ(to_double("1.8e308").error(), error::out_of_range);
  CHECK_EQ(to_double("9999999999999999999e308").error(), error::out_of_range);
  CHECK_EQ(to_double("1e309").error(), error::out_of_range);
  CHECK_EQ(to_double("-1e+9999").error(), error::out_of_range);  // i_number_neg_int_huge_exp
  CHECK_EQ(to_double("1.5e+9999").error(), error::out_of_range); // i_number_pos_double_huge_exp
  CHECK_EQ(to_double("-123123e100000").error(), error::out_of_range); // i_number_real_neg_overflow
  CHECK_EQ(to_double("0.4e0066999999999999999999999999999999999999999999999999999999999"
                     "99999999999999999999999999999999999999999999999969999999006")
               .error(),
           error::out_of_range); // i_number_huge_exp
}

TEST_CASE("doubles are written shortest, as std::to_chars writes them") {
  CHECK_EQ(formatted(0.0), "0");
  CHECK_EQ(formatted(-0.0), "-0");
  CHECK_EQ(formatted(1.0), "1");
  CHECK_EQ(formatted(100.0), "100");
  CHECK_EQ(formatted(0.1), "0.1");
  CHECK_EQ(formatted(-1.5), "-1.5");
  CHECK_EQ(formatted(1e22), "1e+22");
  CHECK_EQ(formatted(1e15), "1e+15");
  CHECK_EQ(formatted(123456.0), "123456");
  CHECK_EQ(formatted(0.001), "0.001");
  CHECK_EQ(formatted(1e-5), "1e-05");
  CHECK_EQ(formatted(5e-324), "5e-324");
  CHECK_EQ(formatted(std::numeric_limits<double>::max()), "1.7976931348623157e+308");
  CHECK_EQ(formatted(2.2250738585072014e-308), "2.2250738585072014e-308");
  CHECK_EQ(formatted(9007199254740992.0), "9007199254740992");
  // A whole number written in full has the value's own digits (as std::to_chars does).
  CHECK_EQ(formatted(123456789012345680000.0), "123456789012345683968");
  CHECK_EQ(formatted(1e21), "1e+21");
  CHECK_EQ(formatted(-2.2250738585072014e-308).size(), max_double_chars);
}

TEST_CASE("an even significand's shortest text may lie on its rounding boundary") {
  // 1e23 is exactly halfway between two doubles; it reads as the even one, so that
  // double's shortest text is "1e+23" only when the interval includes its ends.
  CHECK_EQ(formatted(1e23), std::string("1e+23"));
  CHECK_EQ(formatted(1e23), reference(1e23));
  CHECK(same_bits(read("1e+23"), 1e23));
}

// Pairs of adjacent doubles whose midpoint is a short decimal (d * 10^n, d of at most four
// digits; found with exact rationals): the even one of each pair is written as that
// decimal, through the end of its interval (its lower end for the upper double, its upper
// end for the lower one); the odd one may not use it, since it reads as the even one.
// Random doubles almost never land on such an end.
TEST_CASE("a double whose rounding interval ends on a short decimal is written shortest") {
  constexpr std::uint64_t lower_doubles[] = {
      0x44600326cd894301, 0x4460069efb362cda, 0x44600a1728e316b3, // 2363e18, 2365e18, 2367e18
      0x4470069efb362cda, 0x447017f7df96be17, 0x44702950c3f74f54, // 473e19, 475e19, 477e19
      0x448017f7df96be17, 0x44806eb455799448, 0x4480c570cb5c6a79, // 95e20, 97e20, 99e20
      0x449017f7df96be17, 0x4491c9a62d04ed0c, 0x44937b547a731c01, // 19e21, 21e21, 23e21
      0x44a52d02c7e14af6, 0x44ada56a4b0835bf, 0x44bda56a4b0835bf, // 5e22, 7e22, 14e22
      0x44b52d02c7e14af6, 0x44c52d02c7e14af6, 0x44d52d02c7e14af6, // 1e23, 2e23, 4e23
  };
  int mismatches = 0;
  for (const std::uint64_t lower : lower_doubles) {
    for (const std::uint64_t bits : {lower, lower + 1}) {
      const double v = std::bit_cast<double>(bits);
      if (formatted(v) != reference(v) && ++mismatches <= 5)
        CHECK_EQ(formatted(v), reference(v));
      if (!same_bits(read(formatted(v)), v) && ++mismatches <= 5)
        CHECK_EQ(formatted(v), std::string("(does not read back)"));
    }
  }
  CHECK_EQ(mismatches, 0);
  CHECK_EQ(formatted(std::bit_cast<double>(std::uint64_t{0x44ada56a4b0835c0})), "7e+22");
  CHECK_EQ(formatted(std::bit_cast<double>(std::uint64_t{0x44ada56a4b0835bf})),
           "6.9999999999999996e+22");
}

// With one digit fewer, two texts at the same distance both read back.
TEST_CASE("a double exactly between two shortest texts is written as the even one") {
  CHECK_EQ(formatted(562949953421312.25), "562949953421312.2");
  CHECK_EQ(formatted(562949953421312.75), "562949953421312.8");
  CHECK_EQ(formatted(1125899906842624.25), "1125899906842624.2");
  CHECK_EQ(formatted(1125899906842624.75), "1125899906842624.8");
}

TEST_CASE("powers of two, whose lower neighbour is half as far, are written shortest") {
  int mismatches = 0;
  for (int k = -1074; k <= 1023; ++k) {
    for (const double v : {std::ldexp(1.0, k), std::nextafter(std::ldexp(1.0, k), 0.0)}) {
      if (formatted(v) != reference(v) && ++mismatches <= 5)
        CHECK_EQ(formatted(v), reference(v));
      if (!same_bits(read(formatted(v)), v) && ++mismatches <= 5)
        CHECK_EQ(formatted(v), std::string("(does not read back)"));
    }
  }
  CHECK_EQ(mismatches, 0);
}

TEST_CASE("random doubles are written as std::to_chars writes them and read back") {
  splitmix rng{1};
  int mismatches = 0;
  int round_trip_failures = 0;
  for (int i = 0; i < 200'000; ++i) {
    std::uint64_t bits = rng.next();
    if (i % 4 == 1)
      bits &= 0x800fffffffffffffu; // subnormals
    else if (i % 4 == 2)
      bits = (bits & 0x800fffffffffffffu) |
             (static_cast<std::uint64_t>(1023 + (i % 120) - 60) << 52); // near 1
    const double v = std::bit_cast<double>(bits);
    if (!(v - v == 0)) // NaN or infinity
      continue;
    const std::string text = formatted(v);
    if (text != reference(v) && ++mismatches <= 5)
      CHECK_EQ(text, reference(v));
    if (!same_bits(read(text), v) && ++round_trip_failures <= 5)
      CHECK_EQ(text, std::string("(does not read back)"));
  }
  CHECK_EQ(mismatches, 0);
  CHECK_EQ(round_trip_failures, 0);
}

TEST_CASE("random decimal texts read as strtod reads them") {
  splitmix rng{2};
  int mismatches = 0;
  for (int i = 0; i < 200'000; ++i) {
    // 1 to 40 digits, a point somewhere or none, an exponent from -350 to 350 or none.
    std::string text;
    if (rng.next() % 2 != 0)
      text += '-';
    const int digits = 1 + static_cast<int>(rng.next() % 40);
    const int point = static_cast<int>(rng.next() % (digits + 1));
    for (int d = 0; d < digits; ++d) {
      if (d == point && d > 0)
        text += '.';
      const char c = static_cast<char>('0' + rng.next() % 10);
      text += (d == 0 && digits > 1 && point != 1) ? static_cast<char>('1' + rng.next() % 9) : c;
    }
    if (rng.next() % 3 != 0)
      text += "e" + std::to_string(static_cast<int>(rng.next() % 701) - 350);
    const double expected = reference_read(text);
    const auto got = to_double(text);
    const bool ok = (expected - expected == 0) ? got.has_value() && same_bits(*got, expected)
                                               : !got.has_value();
    if (!ok && ++mismatches <= 5)
      CHECK_EQ(text, std::string("(read differently)"));
  }
  CHECK_EQ(mismatches, 0);
}

TEST_CASE("each error maps to one errc and describes itself") {
  CHECK(to_errc(error::invalid) == vtr::errc::malformed);
  CHECK(to_errc(error::out_of_range) == vtr::errc::out_of_range);
  CHECK_EQ(std::string_view(domain_of(error::invalid).name), "charconv");
  for (int e = 1; e <= static_cast<int>(error::out_of_range); ++e)
    CHECK(std::string_view(describe(static_cast<error>(e))) != "unknown");
  CHECK_EQ(std::string_view(describe(static_cast<error>(0))), "unknown");
}

// The tie tests need a long double that holds a midpoint exactly; Microsoft's is a double.
#if LDBL_MANT_DIG >= 54
namespace {

// The exact midpoint between `v` and the next double up, as significant digits (no
// trailing zeros) and the decimal exponent of the first: a long double holds it exactly
// (64 significant bits, against the 54 a midpoint needs) and glibc prints it exactly.
std::pair<std::string, int> midpoint_digits(double v) {
  const long double mid =
      (static_cast<long double>(v) + static_cast<long double>(std::nextafter(v, 2 * v + 1))) / 2;
  std::string buf(1200, '\0');
  buf.resize(static_cast<std::size_t>(std::snprintf(buf.data(), buf.size(), "%.1100Le", mid)));
  const std::size_t e = buf.find('e');
  std::string digits = buf.substr(0, 1) + buf.substr(2, e - 2);
  while (digits.back() == '0')
    digits.pop_back();
  return {digits, std::atoi(buf.c_str() + e + 1)};
}

std::string number_text(const std::string& digits, int exponent) {
  return digits.substr(0, 1) + (digits.size() > 1 ? "." + digits.substr(1) : "") + "e" +
         std::to_string(exponent);
}

// Doubles whose midpoints the tie tests read near: the edges, then 40 across the
// exponents.
std::vector<double> tie_values() {
  std::vector<double> values = {0.0, // the tie between zero and the least subnormal
                                std::bit_cast<double>(std::uint64_t{1}),
                                std::bit_cast<double>(std::uint64_t{0x123456789}),
                                std::bit_cast<double>(std::uint64_t{0xfffffffffffff}),
                                std::numeric_limits<double>::min(),
                                1.0,
                                0.1,
                                1e23,
                                1e300,
                                std::nextafter(std::numeric_limits<double>::max(), 0.0)};
  splitmix rng{3};
  for (int i = 0; i < 40; ++i) // across the exponents
    values.push_back(std::bit_cast<double>(rng.next() & 0x7fefffffffffffffu));
  return values;
}

// `digits` one unit lower in the last place (borrowing through trailing zeros).
std::string minus_one_unit(std::string digits) {
  std::size_t at = digits.size() - 1;
  while (digits[at] == '0')
    digits[at--] = '9';
  --digits[at];
  return digits;
}

// `digits` one unit higher in the last place (carrying through trailing nines; an
// all-nines string is not given).
std::string plus_one_unit(std::string digits) {
  std::size_t at = digits.size() - 1;
  while (digits[at] == '9')
    digits[at--] = '0';
  ++digits[at];
  return digits;
}

} // namespace

TEST_CASE("texts one unit in the last of 800 digits off a tie read correctly rounded") {
  int mismatches = 0;
  for (const double v : tie_values()) {
    const auto [digits, exponent] = midpoint_digits(v);
    std::vector<std::string> texts = {number_text(digits, exponent)}; // the tie itself
    for (const std::size_t length : {digits.size() + 1, std::size_t{790}, std::size_t{800}}) {
      if (length <= digits.size())
        continue;
      const std::string above = digits + std::string(length - digits.size() - 1, '0') + "1";
      const std::string below = minus_one_unit(digits + std::string(length - digits.size(), '0'));
      texts.push_back(number_text(above, exponent));
      texts.push_back(number_text(below, exponent));
    }
    for (const std::string& text : texts) {
      if (!same_bits(read(text), reference_read(text)) && ++mismatches <= 5)
        CHECK_EQ(text.substr(0, 40) + "...", std::string("(read differently)"));
    }
  }
  CHECK_EQ(mismatches, 0);
}

// A tie's digits cut short read a hair under it, and the cut one unit up a hair over it:
// the texts that sit around the first attempt's limit of kept digits, on both sides.
TEST_CASE("a tie's digits cut short, and one unit over, read correctly rounded") {
  int mismatches = 0;
  int texts_read = 0;
  for (const double v : tie_values()) {
    const auto [digits, exponent] = midpoint_digits(v);
    for (const std::size_t length : {20, 30, 37, 38, 39, 40, 45, 58, 59, 60, 61, 62, 100, 300}) {
      if (length >= digits.size())
        continue;
      const std::string cut = digits.substr(0, length);
      for (const std::string& text :
           {number_text(cut, exponent), number_text(plus_one_unit(cut), exponent)}) {
        ++texts_read;
        if (!same_bits(read(text), reference_read(text)) && ++mismatches <= 5)
          CHECK_EQ(text.substr(0, 40) + "...", std::string("(read differently)"));
      }
    }
  }
  CHECK(texts_read > 1000); // most midpoints have hundreds of digits
  CHECK_EQ(mismatches, 0);
}

// The first attempt keeps 60 digits; the shifts that scale it drop a little each, so its
// bits past the 53rd sit up to about 10^-40 under the exact ones. A tie's digits cut to
// 54 to 64 and one unit added read a hair over the tie, by about as much as that error:
// the first attempt sees "a 4 and nines" for them, and must count enough of those nines
// as too close to call (`half_window`). A midpoint at every binary exponent, since the
// number of shifts, and so the error, grows towards the ends of the range.
TEST_CASE("texts a hair over a tie at every binary exponent read correctly rounded") {
  splitmix rng{6};
  int mismatches = 0;
  for (int biased = 1; biased < 2047; ++biased) {
    const auto bits = (static_cast<std::uint64_t>(biased) << 52) | (rng.next() >> 12);
    const auto [digits, exponent] = midpoint_digits(std::bit_cast<double>(bits));
    for (std::size_t length = 54; length <= 64 && length < digits.size(); ++length) {
      const std::string text = number_text(plus_one_unit(digits.substr(0, length)), exponent);
      if (!same_bits(read(text), reference_read(text)) && ++mismatches <= 5)
        CHECK_EQ(text.substr(0, 40) + "...", std::string("(read differently)"));
    }
  }
  CHECK_EQ(mismatches, 0);
}
#endif

// Long texts at the bottom of the range, where the significand is under 1 or has few bits.
TEST_CASE("long texts around the least subnormal read correctly rounded") {
  std::string digits;
  for (int i = 0; i < 70; ++i)
    digits += static_cast<char>('1' + i % 9);
  for (int exponent = -331; exponent <= -320; ++exponent) {
    for (const char lead : {'1', '2', '4', '5', '9'}) {
      const std::string text = std::string(1, lead) + "." + digits + "e" + std::to_string(exponent);
      CHECK(same_bits(read(text), reference_read(text)));
    }
  }
}

TEST_CASE("an exponent past int's range saturates") {
  CHECK_EQ(to_double("1e4294967297").error(), error::out_of_range); // 2^32 + 1
  CHECK(same_bits(read("1e-4294967297"), 0.0));
  CHECK_EQ(to_double("1e18446744073709551626").error(), error::out_of_range); // 2^64 + 10
}
