// Hexadecimal integers (hex.hpp): the grammar, the limits of each width and the writer's
// padding and refusals, against std::from_chars and std::to_chars where they apply.
#include <array>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <string_view>

#include <vtr/charconv/hex.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::charconv;

namespace {
// Reads from a heap copy of exactly the text's size: a read past its end is out of bounds.
template <class T>
std::expected<T, error> read(std::string_view text) {
  const std::unique_ptr<char[]> copy(new char[text.size()]);
  if (!text.empty())
    std::memcpy(copy.get(), text.data(), text.size());
  return hex_to_integer<T>({copy.get(), text.size()});
}

template <class T>
std::string write(T value, std::size_t digits, std::size_t room) {
  const std::unique_ptr<char[]> out(new char[room]);
  const std::size_t length = format_hex(value, {out.get(), room}, digits);
  return {out.get(), length};
}
} // namespace

TEST_CASE("a hexadecimal digit is read in either case and nothing else is one") {
  for (int c = 0; c < 256; ++c) {
    const char digit = static_cast<char>(c);
    int expected = -1;
    if (const auto at = std::string_view("0123456789abcdef").find(digit); at < 16)
      expected = static_cast<int>(at);
    else if (const auto upper = std::string_view("0123456789ABCDEF").find(digit); upper < 16)
      expected = static_cast<int>(upper);
    CHECK_EQ(hex_digit(digit), expected);
  }
}

TEST_CASE("hexadecimal text of either case, with leading zeros, is read exactly") {
  CHECK_EQ(read<std::uint32_t>("1f78b5").value_or(0), 0x1f78b5u);
  CHECK_EQ(read<std::uint32_t>("1F78B5").value_or(0), 0x1f78b5u);
  CHECK_EQ(read<std::uint8_t>("0").value_or(1), std::uint8_t{0});
  CHECK_EQ(read<std::uint8_t>("00000000000000000000ff").value_or(0), std::uint8_t{255});
  static_assert(hex_to_integer<std::uint16_t>("beef") == std::uint16_t{0xbeef});
}

TEST_CASE("the largest hexadecimal value of each width is read and one more is out of range") {
  CHECK_EQ(read<std::uint8_t>("ff").value_or(0), std::uint8_t{0xff});
  CHECK_EQ(read<std::uint8_t>("100").error_or(error::invalid), error::out_of_range);
  CHECK_EQ(read<std::uint16_t>("ffff").value_or(0), std::uint16_t{0xffff});
  CHECK_EQ(read<std::uint16_t>("10000").error_or(error::invalid), error::out_of_range);
  CHECK_EQ(read<std::uint32_t>("ffffffff").value_or(0), 0xffffffffu);
  CHECK_EQ(read<std::uint32_t>("100000000").error_or(error::invalid), error::out_of_range);
  CHECK_EQ(read<std::uint64_t>("ffffffffffffffff").value_or(0), ~std::uint64_t{0});
  CHECK_EQ(read<std::uint64_t>("10000000000000000").error_or(error::invalid), error::out_of_range);
}

TEST_CASE("text that is not only hexadecimal digits is invalid, even when it is too large") {
  for (const std::string_view text :
       {"", "0x1f", "#1f", "+1", "-1", " 1", "1 ", "1g", "1.", "fffffffffffffffffffffffg"}) {
    CHECK_EQ(read<std::uint32_t>(text).error_or(error::out_of_range), error::invalid);
    CHECK_EQ(read<std::uint64_t>(text).error_or(error::out_of_range), error::invalid);
  }
}

TEST_CASE("a value is written in lower case, padded to the digits asked for") {
  CHECK_EQ(write(std::uint32_t{0x1f78b5}, 6, 6), "1f78b5");
  CHECK_EQ(write(std::uint32_t{0xb5}, 6, 6), "0000b5");
  CHECK_EQ(write(std::uint32_t{0x123456}, 2, 8), "123456");
  CHECK_EQ(write(std::uint8_t{0}, 1, 1), "0");
  CHECK_EQ(write(std::uint8_t{0}, 0, 1), "0");
  CHECK_EQ(write(~std::uint64_t{0}, 1, max_hex_chars<std::uint64_t>), "ffffffffffffffff");
}

TEST_CASE("a buffer too small for the hexadecimal text is left as it was") {
  std::array<char, 6> out{'-', '-', '-', '-', '-', '-'};
  CHECK_EQ(format_hex(std::uint32_t{0x1234567}, std::span<char>(out)), std::size_t{0});
  CHECK_EQ(format_hex(std::uint32_t{1}, std::span<char>(out), 7), std::size_t{0});
  CHECK_EQ(std::string_view(out.data(), out.size()), "------");
}

TEST_CASE("hexadecimal text agrees with the standard library's at every bit length") {
  for (int bits = 0; bits < 64; ++bits)
    for (const std::uint64_t value :
         {std::uint64_t{1} << bits, (std::uint64_t{1} << bits) - 1, 0x9e3779b97f4a7c15u >> bits}) {
      char reference[16];
      const auto end = std::to_chars(reference, reference + sizeof reference, value, 16).ptr;
      const std::string text(reference, end);
      CHECK_EQ(write(value, 1, text.size()), text);
      CHECK_EQ(read<std::uint64_t>(text).value_or(~value), value);
    }
}
