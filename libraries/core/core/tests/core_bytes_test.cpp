// Numbers of bytes and bytes of numbers (bytes.hpp).
#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <vtr/core/bytes.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/testing/testing.hpp>

namespace {

template <class... B>
constexpr std::array<std::byte, sizeof...(B)> bytes(B... b) {
  return {static_cast<std::byte>(b)...};
}

// Every value that has a bit alone, the ends of the type, and what crosses its sign.
template <class T>
bool comes_back() {
  using limits = std::numeric_limits<T>;
  bool same = true;
  const auto check = [&](T v) {
    same = same && vtr::from_be<T>(vtr::to_be(v)) == v && vtr::from_le<T>(vtr::to_le(v)) == v;
  };
  for (int bit = 0; bit < limits::digits; ++bit)
    check(static_cast<T>(T{1} << bit));
  check(limits::min()), check(limits::max()), check(0), check(static_cast<T>(-1));
  return same;
}

} // namespace

TEST_CASE("bytes: made when the program is compiled") {
  constexpr auto number = vtr::from_be<std::uint16_t>(bytes(0x12, 0x34));
  constexpr auto back = vtr::to_be(std::uint32_t{0x01020304});
  CHECK_EQ(number, 0x1234);
  CHECK(back == bytes(1, 2, 3, 4));
}

TEST_CASE("bytes: the first byte is the most significant one, or the least") {
  const auto four = bytes(0x81, 0x02, 0x03, 0x84);
  CHECK_EQ(vtr::from_be<std::uint32_t>(four), 0x81020384u);
  CHECK_EQ(vtr::from_le<std::uint32_t>(four), 0x84030281u);
  CHECK(vtr::to_be(0x81020384u) == four);
  CHECK(vtr::to_le(0x84030281u) == four);
  const auto eight = bytes(0xf1, 2, 3, 4, 5, 6, 7, 0xf8);
  CHECK_EQ(vtr::from_be<std::uint64_t>(eight), 0xf1020304050607f8u);
  CHECK_EQ(vtr::from_le<std::uint64_t>(eight), 0xf8070605040302f1u);
}

TEST_CASE("bytes: a signed number keeps its sign") {
  CHECK_EQ(vtr::from_be<std::int16_t>(bytes(0xff, 0x80)), -128);
  CHECK_EQ(vtr::from_le<std::int16_t>(bytes(0x00, 0x80)), -32768);
  CHECK_EQ(vtr::from_be<std::int8_t>(bytes(0xfe)), -2);
  CHECK(vtr::to_be(std::int16_t{-2}) == bytes(0xff, 0xfe));
}

TEST_CASE("bytes: each number comes back, in each size") {
  CHECK(comes_back<std::uint8_t>());
  CHECK(comes_back<std::int8_t>());
  CHECK(comes_back<std::uint16_t>());
  CHECK(comes_back<std::int16_t>());
  CHECK(comes_back<std::uint32_t>());
  CHECK(comes_back<std::int32_t>());
  CHECK(comes_back<std::uint64_t>());
  CHECK(comes_back<std::int64_t>());
}

TEST_CASE("bytes: a part of an array, by a span with a fixed length") {
  auto axes = bytes(0, 1, 0xff, 0xfe, 0, 3);
  CHECK_EQ(vtr::from_be<std::int16_t>(std::span(axes).subspan<2, 2>()), -2);
  const auto& fixed = axes;
  CHECK_EQ(vtr::from_le<std::uint16_t>(std::span(fixed).last<2>()), 0x0300);
}

TEST_CASE("bytes: the same bytes as endian.hpp's, which go by pointer") {
  const auto four = bytes(0x9a, 0xbc, 0xde, 0xf0);
  CHECK_EQ(vtr::from_be<std::uint32_t>(four), vtr::load_be32(four.data()));
  CHECK_EQ(vtr::from_le<std::uint32_t>(four), vtr::load_le32(four.data()));
}
