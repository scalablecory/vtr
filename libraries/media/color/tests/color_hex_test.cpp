// Colors as text (hex.hpp): what is read, what is refused, and that reading and writing agree.
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string_view>

#include <vtr/color/hex.hpp>
#include <vtr/testing/testing.hpp>

namespace c = vtr::color;
using namespace vtr::color::literals;

namespace {
// Reads from a heap copy of exactly the text's size: a read past its end is out of bounds.
std::optional<std::uint32_t> read(std::string_view text) {
  const std::unique_ptr<char[]> copy(new char[text.size()]);
  if (!text.empty())
    std::memcpy(copy.get(), text.data(), text.size());
  return c::parse_hex_code({copy.get(), text.size()});
}
} // namespace

TEST_CASE("six digits are read with or without the hash, in either case") {
  for (const std::string_view text : {"#1f78b5", "1f78b5", "#1F78B5", "1F78b5"})
    CHECK_EQ(read(text).value_or(0), 0x1f78b5u);
  CHECK_EQ(read("000000").value_or(1), 0u);
  CHECK_EQ(read("#ffffff").value_or(0), 0xffffffu);
}

TEST_CASE("three digits are each doubled") {
  CHECK_EQ(read("#17b").value_or(0), 0x1177bbu);
  CHECK_EQ(read("F0a").value_or(0), 0xff00aau);
}

TEST_CASE("anything else is no color") {
  for (const std::string_view text :
       {"", "#", "1", "12", "1234", "12345", "1234567", "12345678", "##12345", "#12345g", "12 456",
        " 1f78b5", "1f78b5 ", "0x1f78", "+12345", "-12", "#1f78b5#", "red"})
    CHECK(!read(text).has_value());
  CHECK(!c::parse_hex("#12").has_value());
}

TEST_CASE("a view into a longer text reads its own digits only") {
  const std::string_view longer = "#1f78b5";
  CHECK(!c::parse_hex_code(longer.substr(0, 6)).has_value());
  CHECK_EQ(c::parse_hex_code(longer.substr(0, 4)).value_or(0), 0x11ff77u);
}

TEST_CASE("a number is written with six digits in lower case") {
  CHECK_EQ(c::to_hex(0x1F78B5u).view(), "#1f78b5");
  CHECK_EQ(c::to_hex(0x00000au).view(), "#00000a");
  CHECK_EQ(c::to_hex(0xff123456u).view(), "#123456");
  CHECK_EQ(std::strlen(c::to_hex(0u).c_str()), std::size_t{7});
}

TEST_CASE("a color is written rounded to 8 bits, and cut off outside 0 to 1") {
  CHECK_EQ(c::to_hex(c::color<c::srgb>{1.0f, 0.5f, 0.0f}).view(), "#ff8000");
  CHECK_EQ(c::to_hex(c::color<c::srgb, double>{-0.5, 2.0, 1.0}).view(), "#00ffff");
}

TEST_CASE("what is written reads back, for every value of every channel") {
  for (std::uint32_t value = 0; value < 256; ++value)
    for (int shift = 0; shift <= 16; shift += 8) {
      const std::uint32_t code = value << shift;
      CHECK_EQ(read(c::to_hex(code).view()).value_or(~code), code);
      const auto back = c::parse_hex(c::to_hex(code));
      REQUIRE(back.has_value());
      CHECK_EQ(c::to_hex(*back).view(), c::to_hex(code).view());
    }
}

TEST_CASE("a literal is the color its text is") {
  constexpr auto brand = 0x1f78b5_srgb;
  CHECK_EQ(c::to_hex(brand).view(), "#1f78b5");
  static_assert(c::to_hex(0x1f78b5_srgb).view() == "#1f78b5");
}
