// The suite of wide-text. Included by wide_text_test.cpp (the target's native limb) and
// wide_text32_test.cpp (VTR_WIDE_LIMB_BITS=32), so both limb sizes pass the same cases.
//
// Texts are compared with a decimal counter that knows nothing of limbs: a string of digits
// that is doubled, and has one added, digit by digit.
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>
#include <vtr/wide/text.hpp>

#ifndef WIDE_SUITE
#error "define WIDE_SUITE (the test-name prefix) before including"
#endif

namespace {
namespace wide = vtr::wide;
using vtr::charconv::error;

// digits = digits * 2 + bit, as on paper.
void double_it(std::string& digits, bool bit) {
  int carry = bit ? 1 : 0;
  for (std::size_t i = digits.size(); i-- > 0;) {
    const int sum = (digits[i] - '0') * 2 + carry;
    digits[i] = static_cast<char>('0' + sum % 10);
    carry = sum / 10;
  }
  if (carry != 0)
    digits.insert(digits.begin(), static_cast<char>('0' + carry));
}

template <std::size_t Bits>
std::string on_paper(const wide::UInt<Bits>& value) {
  std::string digits = "0";
  for (std::size_t i = Bits; i-- > 0;)
    double_it(digits, value.bit(i));
  return digits;
}

// `digits`, a number from 0 up, and one more.
std::string one_more(std::string digits) {
  std::size_t at = digits.size();
  while (at > 0 && digits[at - 1] == '9')
    digits[--at] = '0';
  if (at == 0)
    return "1" + digits;
  ++digits[at - 1];
  return digits;
}

template <class Number>
bool there_and_back(const Number& value, const std::string& expected) {
  const auto text = wide::text(value);
  const auto back = wide::from_text<Number>(expected);
  return text == std::string_view(expected) && std::strlen(text.c_str()) == expected.size() &&
         back && *back == value;
}

template <class Number>
bool refused(std::string_view text, error why) {
  const auto number = wide::from_text<Number>(text);
  return !number && number.error() == why;
}

// splitmix64: a fixed-seed stream.
struct stream {
  std::uint64_t state;
  std::uint64_t next() noexcept {
    std::uint64_t mixed = (state += 0x9e3779b97f4a7c15ull);
    mixed = (mixed ^ (mixed >> 30)) * 0xbf58476d1ce4e5b9ull;
    mixed = (mixed ^ (mixed >> 27)) * 0x94d049bb133111ebull;
    return mixed ^ (mixed >> 31);
  }
};

// Random values of every length, 0 included; as an Int of either sign too.
template <std::size_t Bits>
bool random_values() {
  stream random{Bits};
  for (int i = 0; i < 400; ++i) {
    wide::UInt<Bits> value;
    for (std::size_t word = 0; word < Bits / 64; ++word)
      value = (value << 32 << 32) | wide::UInt<Bits>(random.next());
    value >>= random.next() % (Bits + 1);
    if (!there_and_back(value, on_paper(value)))
      return false;
    const wide::Int<Bits> number(value >> 1);
    const std::string digits = on_paper(value >> 1);
    if (!there_and_back(number, digits))
      return false;
    if (!number.is_zero() && !there_and_back(-number, "-" + digits))
      return false;
  }
  return true;
}

// The ends of the range, the room that they need, and one step past them.
template <std::size_t Bits>
bool limits() {
  using unsigned_number = wide::UInt<Bits>;
  using number = wide::Int<Bits>;
  const std::string most = on_paper(unsigned_number::max());
  const std::string highest = on_paper(number::max().magnitude());
  const std::string lowest = "-" + one_more(highest);
  return there_and_back(unsigned_number::max(), most) && there_and_back(number::max(), highest) &&
         there_and_back(number::min(), lowest) &&
         decltype(wide::text(unsigned_number()))::capacity == most.size() &&
         decltype(wide::text(number()))::capacity == lowest.size() &&
         refused<unsigned_number>(one_more(most), error::out_of_range) &&
         refused<unsigned_number>(most + "0", error::out_of_range) &&
         refused<number>(one_more(highest), error::out_of_range) &&
         refused<number>("-" + one_more(one_more(highest)), error::out_of_range) &&
         refused<number>(most, error::out_of_range) &&
         refused<number>("-" + most, error::out_of_range);
}

} // namespace

TEST_CASE(WIDE_SUITE ": a number of any width is written and read back") {
  CHECK(random_values<64>());
  CHECK(random_values<128>());
  CHECK(random_values<192>());
  CHECK(random_values<256>());
  CHECK(random_values<832>());
}

TEST_CASE(WIDE_SUITE ": the ends of the range fit, and one step past them does not") {
  CHECK(limits<64>());
  CHECK(limits<128>());
  CHECK(limits<192>());
  CHECK(limits<256>());
  CHECK(limits<512>());
  CHECK(limits<832>());
}

TEST_CASE(WIDE_SUITE ": a number that was too large stays so, wherever its digits are grouped") {
  // 2^128, of which a UInt<128> keeps 0, and 25 digits more, which would fit again if that
  // were forgotten. The zeros in front move the end of a group over it.
  const std::string too_large = "340282366920938463463374607431768211456" + std::string(25, '7');
  for (std::size_t zeros = 0; zeros < 40; ++zeros)
    CHECK(refused<wide::uint128>(std::string(zeros, '0') + too_large, error::out_of_range));
}

TEST_CASE(WIDE_SUITE ": digits are written in groups, and no zero of a group is lost") {
  std::string digits = "1";
  wide::uint256 power(1u);
  for (int zeros = 0; zeros <= 77; ++zeros) {
    CHECK(there_and_back(power, digits));
    CHECK(there_and_back(power + wide::uint256(1u), one_more(digits)));
    if (zeros > 0)
      CHECK(there_and_back(power - wide::uint256(1u), std::string(digits.size() - 1, '9')));
    digits += '0';
    power *= wide::uint256(10u);
  }
  CHECK(wide::text(wide::uint256()) == "0");
  CHECK(wide::text(wide::int128()) == "0");
}

TEST_CASE(WIDE_SUITE ": what is no number is refused, wherever the wrong character stands") {
  for (const char* text : {"", "-", "+1", " 1", "1 ", "12,5", "1.0", "0x10", "1e3", "--1", "1-"}) {
    CHECK(refused<wide::uint256>(text, error::invalid));
    CHECK(refused<wide::int256>(text, error::invalid));
  }
  CHECK(refused<wide::uint128>("-1", error::invalid));
  CHECK(refused<wide::uint128>("-0", error::invalid));
  // Also behind digits that are too many already: the text is wrong, not the number's size.
  for (std::size_t at = 0; at < 60; ++at) {
    for (const char wrong : {'/', ':', '\0', static_cast<char>(0xb1)}) {
      std::string text(60, '7');
      text[at] = wrong;
      CHECK(refused<wide::uint128>(text, error::invalid));
    }
  }
}

TEST_CASE(WIDE_SUITE ": zeros in front do not count, and -0 is 0") {
  CHECK(wide::from_text<wide::uint128>(std::string(500, '0') + "42") == wide::uint128(42u));
  CHECK(wide::from_text<wide::int128>("-" + std::string(500, '0') + "42") == wide::int128(-42));
  CHECK(wide::from_text<wide::int128>("-0") == wide::int128(0));
}

TEST_CASE(WIDE_SUITE ": both work in constants") {
  constexpr auto written = wide::text(wide::uint256(1u) << 200);
  CHECK(written == "1606938044258990275541962092341162602522202993782792835301376");
  constexpr auto lowest = wide::from_text<wide::int128>("-170141183460469231731687303715884105728");
  CHECK(lowest == wide::int128::min());
  constexpr auto refusal = wide::from_text<wide::uint128>("12,5");
  CHECK(!refusal);
  CHECK_EQ(wide::limb_bits, WIDE_TEXT_LIMB_BITS);
}
