// The writer that cannot leave its span, and read_text (writer.hpp).
#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/field_coding/writer.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace fc = vtr::field_coding;
using std::string_view_literals::operator""sv;

namespace {

std::string hex(std::span<const std::byte> bytes) {
  std::string out;
  for (const std::byte b : bytes) {
    out += "0123456789abcdef"[std::to_integer<unsigned>(b) >> 4];
    out += "0123456789abcdef"[std::to_integer<unsigned>(b) & 15];
  }
  return out;
}

// The header field of RFC 7541 C.2.1 in Huffman code, as a program writes it.
constexpr void write_header(fc::writer& out) {
  out.integer(0, 4, 0x10);
  out.string("Custom-Key", {.lowercase = true});
  out.string("custom-value");
}

constexpr std::size_t header_size = [] {
  fc::writer out({});
  write_header(out);
  return out.needed();
}();

constexpr auto prepared = [] {
  std::array<std::byte, header_size> bytes{};
  fc::writer out(bytes);
  write_header(out);
  return bytes;
}();

} // namespace

TEST_CASE("field-coding writer: the RFC's bytes, at compile time too") {
  CHECK_EQ(hex(prepared), "108825a849e95ba97d7f8925a849e95bb8e8b4bf"sv); // RFC 7541 C.4.3
  std::array<std::byte, 64> room{};
  fc::writer number(room);
  number.integer(1337, 5); // C.1.2
  number.integer(10, 5, 0xe0);
  number.integer(42u, 8); // C.1.3
  CHECK_EQ(hex(number.written()), "1f9a0aea2a"sv);
  fc::writer plain(room);
  plain.string("custom-key", {.pack = false}); // C.2.1
  CHECK_EQ(hex(plain.written()), "0a637573746f6d2d6b6579"sv);
}

TEST_CASE("field-coding writer: a text as encode_string writes it, at each prefix") {
  for (const std::string_view text : {""sv, "a"sv, "Custom-Key"sv, "\xff\xfe\x01"sv, "~~~~"sv,
                                      "a text of more than thirty characters, 0123456789"sv})
    for (const bool lowercase : {false, true})
      for (const bool pack : {false, true}) {
        std::array<std::byte, 128> room{};
        std::array<std::byte, 128> old{};
        const auto check = [&](int prefix, std::size_t size) {
          fc::writer out(room);
          out.string(text, {.prefix = prefix, .lowercase = lowercase, .pack = pack});
          CHECK_EQ(hex(out.written()), hex(std::span(old).first(size)));
        };
        check(7, fc::encode_string<7>(old.data(), text, lowercase, pack));
        check(5, fc::encode_string<5>(old.data(), text, lowercase, pack));
        check(3, fc::encode_string<3>(old.data(), text, lowercase, pack));
      }
  std::array<std::byte, 64> room{};
  fc::writer h3(room);
  h3.string("custom-key", {.prefix = 3, .bits = 0x30});
  CHECK_EQ(hex(h3.written()), "3f0125a849e95ba97d7f"sv); // RFC 9204 4.5.6: 0011 1 111, 1
}

TEST_CASE("field-coding writer: nothing leaves the span, and there is no hole") {
  for (std::size_t size = 0; size <= prepared.size(); ++size) {
    const auto room = std::make_unique<std::byte[]>(size); // exact: ASan sees a byte behind it
    fc::writer out({room.get(), size});
    write_header(out);
    CHECK_EQ(out.needed(), prepared.size());
    CHECK_EQ(out.fits(), size == prepared.size());
    CHECK_EQ(out.written().size(), out.fits() ? prepared.size() : 0);
  }
  // The byte behind a span that is one short stays as it is.
  std::array<std::byte, 4> longer{};
  fc::writer three({longer.data(), 3});
  three.string("abc", {.pack = false});
  CHECK(!three.fits());
  CHECK_EQ(hex(longer), "00000000"sv);
  // A short one behind a long one that did not fit is not written.
  std::array<std::byte, 4> room{};
  fc::writer out(room);
  out.integer(1, 8);
  out.string("0123456789", {.pack = false});
  out.integer(2, 8);
  CHECK(!out.fits());
  CHECK_EQ(hex(room), "01000000"sv);
  CHECK_EQ(out.needed(), 13u);
}

TEST_CASE("field-coding writer: the largest number, and none that no reader takes") {
  std::array<std::byte, 16> room{};
  fc::writer out(room);
  constexpr std::uint64_t most = (std::uint64_t{1} << 62) - 1;
  out.integer(most, 1);
  const auto back = fc::decode_integer<std::uint64_t>(out.written(), 1);
  REQUIRE(back.has_value());
  CHECK_EQ(back->value, most);
}

TEST_CASE("field-coding writer: a program's mistake panics") {
  using vtr::testing::panics;
  static std::array<std::byte, 16> room{};
  CHECK(panics([] { fc::writer(room).integer(-1, 8); }));
  CHECK(panics([] { fc::writer(room).integer(std::uint64_t{1} << 62, 8); }));
  CHECK(panics([] { fc::writer(room).integer(1, 0); }));
  CHECK(panics([] { fc::writer(room).integer(1, 9); }));
  CHECK(panics([] { fc::writer(room).integer(1, 4, 0x08); }));
  CHECK(panics([] { fc::writer(room).integer(1, 4, 0x100); }));
  CHECK(panics([] { fc::writer(room).string("a", {.prefix = 0}); }));
  CHECK(panics([] { fc::writer(room).string("a", {.prefix = 8}); }));
  CHECK(panics([] { fc::writer(room).string("a", {.prefix = 3, .bits = 0x08}); }));
  CHECK(!panics([] { fc::writer(room).string("a", {.prefix = 3, .bits = 0x10}); }));
}

TEST_CASE("field-coding read_text: what the writer wrote, one after another") {
  std::array<std::byte, 64> bytes{};
  fc::writer out(bytes);
  out.string("first");
  out.string("a longer one");
  out.string("", {.pack = false});
  out.string("last", {.prefix = 3, .bits = 0x20});
  const auto sent = out.written();
  std::size_t at = 0;
  std::array<char, 8> room{};
  const auto first = fc::read_text(sent, at, room);
  REQUIRE(first.has_value());
  CHECK_EQ(*first, "first"sv);
  const auto second = fc::read_text(sent, at, room); // 12 characters, room for 8
  REQUIRE(!second.has_value());
  CHECK(second.error() == fc::text_error::too_long);
  const auto third = fc::read_text(sent, at, room); // and on, behind the long one
  REQUIRE(third.has_value());
  CHECK(third->empty());
  const auto last = fc::read_text(sent, at, std::span(room).first(4), 3); // exactly enough
  REQUIRE(last.has_value());
  CHECK_EQ(*last, "last"sv);
  CHECK_EQ(at, sent.size());
  std::size_t again = 0;
  const auto one_short = fc::read_text(sent, again, std::span(room).first(4)); // "first" has 5
  REQUIRE(!one_short.has_value());
  CHECK(one_short.error() == fc::text_error::too_long);
  const auto none = fc::read_text(sent, at, room);
  REQUIRE(!none.has_value());
  CHECK(none.error() == fc::text_error::broken);
  CHECK_EQ(at, sent.size());
}

TEST_CASE("field-coding read_text: a broken text leaves the position") {
  std::array<char, 8> room{};
  for (const std::vector<std::byte>& in :
       {std::vector<std::byte>{},
        {std::byte{0x02}, std::byte{'a'}}, // one byte short
        {std::byte{0x7f}},
        {std::byte{0x81}, std::byte{0x00}}}) { // the last: padding that is not all ones
    std::size_t at = 0;
    const auto got = fc::read_text(in, at, room);
    REQUIRE(!got.has_value());
    CHECK(got.error() == fc::text_error::broken);
    CHECK_EQ(at, 0u);
  }
  CHECK(std::string_view(fc::describe(fc::text_error::broken)) !=
        fc::describe(fc::text_error::too_long));
  // A position at the end, and one behind it, which only a mistake of the program gives.
  std::size_t behind = 3;
  CHECK(!fc::read_text(std::array<std::byte, 2>{}, behind, room).has_value());
  CHECK_EQ(behind, 3u);
}

TEST_CASE("field-coding read_integer: numbers one after another, and why not") {
  constexpr auto sum = [] { // while compiling, too
    std::array<std::byte, 16> room{};
    fc::writer out(room);
    out.integer(1337, 5, 0xe0);
    out.integer(2, 7, 0x80);
    std::size_t at = 0;
    const auto first = fc::read_integer(out.written(), at, 5);
    const auto second = fc::read_integer(out.written(), at, 7);
    return first && second && at == 4 ? *first * 10 + *second : 0;
  }();
  CHECK_EQ(sum, 13372u);

  std::array<std::byte, 16> room{};
  fc::writer out(room);
  out.integer(1, 8);
  out.integer(std::uint64_t{1} << 40, 6);
  const auto sent = out.written();
  std::size_t at = 1;
  const auto wide = fc::read_integer(sent, at, 6); // more than 32 bits
  REQUIRE(!wide.has_value());
  CHECK(wide.error() == fc::error::integer_overflow);
  CHECK_EQ(at, 1u);
  const auto all = fc::read_integer<std::uint64_t>(sent, at, 6);
  REQUIRE(all.has_value());
  CHECK_EQ(*all, std::uint64_t{1} << 40);
  CHECK_EQ(at, sent.size());
  const auto none = fc::read_integer(sent, at, 6); // the end
  REQUIRE(!none.has_value());
  CHECK(none.error() == fc::error::truncated);
  std::size_t behind = sent.size() + 1;
  CHECK(!fc::read_integer(sent, behind, 6).has_value());
  std::size_t cut = 1;
  const auto part = fc::read_integer<std::uint64_t>(sent.first(3), cut, 6);
  REQUIRE(!part.has_value());
  CHECK(part.error() == fc::error::truncated);
  CHECK_EQ(cut, 1u);

  const std::string_view texts[] = {fc::describe(fc::error::truncated),
                                    fc::describe(fc::error::integer_overflow),
                                    fc::describe(fc::error::huffman)};
  CHECK(texts[0] != texts[1]);
  CHECK(texts[1] != texts[2]);
  CHECK(texts[0] != texts[2]);
}

TEST_CASE("field-coding reading: a prefix that no byte has panics") {
  using vtr::testing::panics;
  static constexpr std::array<std::byte, 4> in{};
  static std::array<char, 4> room{};
  static std::size_t at = 0;
  CHECK(panics([] { (void)fc::read_integer(in, at, 0); }));
  CHECK(panics([] { (void)fc::read_integer(in, at, 9); }));
  CHECK(!panics([] { (void)fc::read_integer(in, at, 8); }));
  CHECK(panics([] { (void)fc::read_text(in, at, room, 0); }));
  CHECK(panics([] { (void)fc::read_text(in, at, room, 8); }));
}
