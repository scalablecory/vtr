// Prefix integers (RFC 7541 5.1, C.1) at both widths, the Huffman code both ways
// (Appendix B, C.4.1) with its padding and EOS errors, and string literals with the
// prefixes QPACK uses (RFC 9204 4.1.2).
#include "../fuzz/huffman_reference.hpp"
#include <vtr/field_coding/huffman.hpp>
#include <vtr/field_coding/integer.hpp>
#include <vtr/testing/testing.hpp>

#include <string>
#include <vector>

namespace fc = vtr::field_coding;

namespace {

std::vector<std::byte> unhex(std::string_view h) {
  std::vector<std::byte> out;
  auto nib = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
  for (std::size_t i = 0; i + 1 < h.size(); i += 2)
    out.push_back(static_cast<std::byte>(nib(h[i]) * 16 + nib(h[i + 1])));
  return out;
}
std::string hex(std::span<const std::byte> b) {
  static const char* d = "0123456789abcdef";
  std::string s;
  for (auto x : b) {
    s += d[static_cast<unsigned>(x) >> 4];
    s += d[static_cast<unsigned>(x) & 15];
  }
  return s;
}

} // namespace

TEST_CASE("field-coding integers: RFC 7541 C.1 examples, limits and truncation") {
  std::byte b[8];
  CHECK_EQ(fc::encode_integer(b, 10u, 5, 0), 1u);
  CHECK_EQ(hex({b, 1}), std::string("0a"));
  CHECK_EQ(fc::encode_integer(b, 1337u, 5, 0), 3u);
  CHECK_EQ(hex({b, 3}), std::string("1f9a0a"));
  CHECK_EQ(fc::encode_integer(b, 42u, 8, 0), 1u);
  CHECK_EQ(hex({b, 1}), std::string("2a"));
  CHECK_EQ(fc::integer_size(1337u, 5), 3u);
  auto v = fc::decode_integer(unhex("1f9a0a"), 5);
  REQUIRE(v.has_value());
  CHECK_EQ(v->value, 1337u);
  CHECK_EQ(v->used, 3u);
  // The largest 32-bit value round trips; one more overflows.
  CHECK_EQ(fc::encode_integer(b, 0xffffffffu, 7, 0), 6u);
  v = fc::decode_integer({b, 6}, 7);
  REQUIRE(v.has_value());
  CHECK_EQ(v->value, 0xffffffffu);
  CHECK(fc::decode_integer(unhex("7f81ffffff0f"), 7).error() == fc::error::integer_overflow);
  // Six continuation octets, even of zeros, are refused.
  CHECK(fc::decode_integer(unhex("7f808080808000"), 7).error() == fc::error::integer_overflow);
  CHECK(fc::decode_integer(unhex("1f9a"), 5).error() == fc::error::truncated);
  CHECK(fc::decode_integer({}, 5).error() == fc::error::truncated);
}

TEST_CASE("field-coding integers: the 64-bit width takes 62 bits and nine continuation octets") {
  std::byte b[16];
  constexpr std::uint64_t max62 = (std::uint64_t{1} << 62) - 1;
  const std::size_t n = fc::encode_integer(b, max62, 3, 0x20);
  CHECK_EQ(n, fc::integer_size(max62, 3));
  CHECK_EQ(n, 10u); // the prefix octet and nine more: the most the width accepts
  CHECK_EQ(static_cast<unsigned>(b[0]), 0x27u); // the bits above the prefix are kept
  auto v = fc::decode_integer<std::uint64_t>({b, n}, 3);
  REQUIRE(v.has_value());
  CHECK_EQ(v->value, max62);
  CHECK_EQ(v->used, n);
  // 2^62 is past the width; so is a tenth continuation octet, even of zeros.
  CHECK(fc::encode_integer(b, max62 + 1, 3, 0) == 10u);
  CHECK(fc::decode_integer<std::uint64_t>({b, 10}, 3).error() == fc::error::integer_overflow);
  CHECK(fc::decode_integer<std::uint64_t>(unhex("0780808080808080808000"), 3).error() ==
        fc::error::integer_overflow);
  // Nine zero continuation octets and a last one are refused, eight and a last are read.
  auto eight = fc::decode_integer<std::uint64_t>(unhex("07808080808080808001"), 3);
  REQUIRE(eight.has_value());
  CHECK_EQ(eight->value, 7u + (std::uint64_t{1} << 56));
  // The 32-bit width refuses what the 64-bit one reads.
  CHECK(fc::decode_integer({b, n}, 3).error() == fc::error::integer_overflow);
  CHECK(fc::decode_integer<std::uint64_t>(unhex("07ff"), 3).error() == fc::error::truncated);
}

TEST_CASE("field-coding Huffman: every symbol both ways, and the padding and EOS errors") {
  std::string all;
  for (int c = 0; c < 256; ++c)
    all += static_cast<char>(c);
  std::vector<std::byte> enc(fc::huffman_size(all));
  CHECK_EQ(fc::huffman_encode(all, enc.data()), enc.size());
  std::string back(all.size(), '\0');
  auto n = fc::huffman_decode(enc, back);
  REQUIRE(n.has_value());
  CHECK_EQ(*n, all.size());
  CHECK(back == all);
  // Every symbol alone (its padding differs per length).
  for (int c = 0; c < 256; ++c) {
    const char s[1] = {static_cast<char>(c)};
    std::byte e[8];
    const std::size_t k = fc::huffman_encode({s, 1}, e);
    char o[2];
    auto r = fc::huffman_decode({e, k}, o);
    REQUIRE(r.has_value());
    CHECK_EQ(*r, 1u);
    CHECK_EQ(o[0], s[0]);
  }
  // RFC 7541 C.4.1.
  std::byte e[32];
  const std::size_t k = fc::huffman_encode("www.example.com", e);
  CHECK_EQ(hex({e, k}), std::string("f1e3c2e5f23a6ba0ab90f4ff"));
  // A short output gets the length and a prefix.
  char small[3];
  auto r = fc::huffman_decode({e, k}, small);
  REQUIRE(r.has_value());
  CHECK_EQ(*r, 15u);
  CHECK_EQ(std::string_view(small, 3), std::string_view("www"));
  char o[64];
  // 8 bits of padding, padding that is not ones, EOS inside.
  CHECK(fc::huffman_decode(unhex("ff"), o).error() == fc::error::huffman);
  CHECK(fc::huffman_decode(unhex("1fff"), o).error() == fc::error::huffman); // 'a' + 11 ones
  CHECK(fc::huffman_decode(unhex("00"), o).error() == fc::error::huffman);   // '0' + 000
  CHECK(fc::huffman_decode(unhex("fffffffc"), o).error() == fc::error::huffman);
  CHECK(fc::huffman_decode(unhex("ffffffff"), o).error() == fc::error::huffman);
  // '0' (00000) then 111 of padding.
  r = fc::huffman_decode(unhex("07"), o);
  REQUIRE(r.has_value());
  CHECK_EQ(*r, 1u);
  CHECK_EQ(o[0], '0');
  CHECK_EQ(*fc::huffman_decode({}, o), 0u);
}

TEST_CASE("field-coding Huffman: decodes and refuses what a decoder without tables does") {
  auto same = [](const std::vector<std::byte>& in) {
    std::vector<char> out(in.size() * 8 / 5 + 1);
    const auto got = fc::huffman_decode(in, out);
    const auto expected = fc::testing::reference_decode(in);
    return got.has_value() == expected.has_value() &&
           (!got || std::string_view(out.data(), *got) == *expected);
  };
  // Every input of one and of two octets: each padding after each short code.
  bool all = true;
  for (unsigned a = 0; a < 256; ++a) {
    all = all && same({static_cast<std::byte>(a)});
    for (unsigned b = 0; b < 256; ++b)
      all = all && same({static_cast<std::byte>(a), static_cast<std::byte>(b)});
  }
  CHECK(all);
  // Two symbols, the second at each place among short codes: across the edge of the 64 bits
  // held, a long code after short ones and the reverse.
  bool placed = true;
  for (int c = 0; c < 256; ++c)
    for (std::size_t before = 0; before < 14; ++before) {
      const std::string text =
          std::string(before, 'a') + static_cast<char>(c) + std::string(before, '0') + '\\';
      std::vector<std::byte> in(fc::huffman_size(text));
      fc::huffman_encode(text, in.data());
      placed = placed && same(in);
      in.back() ^= std::byte{1}; // the last bit of the padding, or of the last code
      placed = placed && same(in);
      in.pop_back(); // cut short
      placed = placed && same(in);
    }
  CHECK(placed);
}

TEST_CASE("field-coding Huffman: writes nothing past an exact-size output that is too short") {
  const std::string text = "aaaaaaaa\\\\aaaaaaaa"; // codes of 5 and of 19 bits
  std::vector<std::byte> in(fc::huffman_size(text));
  fc::huffman_encode(text, in.data());
  for (std::size_t size = 0; size <= text.size(); ++size) {
    std::vector<char> out(size);
    const auto n = fc::huffman_decode(in, out);
    REQUIRE(n.has_value());
    CHECK_EQ(*n, text.size());
    CHECK(std::string_view(out.data(), size) == text.substr(0, size));
  }
}

TEST_CASE("field-coding literals: the H bit sits above each prefix, and reading finds the octets") {
  // QPACK's 3-bit name prefix (a literal field line with a literal name, 0x20 and N above).
  std::byte b[64];
  const std::size_t n = fc::encode_string<3>(b, "custom-key", false, true);
  CHECK_EQ(n, fc::string_size<3>("custom-key", false, true));
  CHECK_EQ(static_cast<unsigned>(b[0]) & 0xf8u, 0x08u); // bits above H zero, H=1
  std::size_t at = 0;
  auto s = fc::read_string<3>({b, n}, at);
  REQUIRE(s.has_value());
  CHECK(s->huffman);
  CHECK_EQ(at, n);
  char o[32];
  auto len = fc::decode_string(*s, o);
  REQUIRE(len.has_value());
  CHECK_EQ(std::string_view(o, *len), std::string_view("custom-key"));
  // Raw (Huffman off, or longer coded): no H bit, the octets as given, lowercased if asked.
  const std::size_t m = fc::encode_string<5>(b, "X-Raw", true, false);
  CHECK_EQ(static_cast<unsigned>(b[0]), 0x05u); // H=0 length 5
  b[0] |= std::byte{0x40};                      // a representation's bits above H
  at = 0;
  s = fc::read_string<5>({b, m}, at);
  REQUIRE(s.has_value());
  CHECK(!s->huffman);
  CHECK_EQ(at, m);
  len = fc::decode_string(*s, o);
  REQUIRE(len.has_value());
  CHECK_EQ(std::string_view(o, *len), std::string_view("x-raw"));
  // A literal after another starts where the first ended.
  std::byte two[64];
  const std::size_t first = fc::encode_string(two, "ab", false, false);
  const std::size_t second = fc::encode_string(two + first, "cde", false, false);
  at = first;
  s = fc::read_string({two, first + second}, at);
  REQUIRE(s.has_value());
  CHECK_EQ(s->raw.size(), 3u);
  CHECK(s->raw.data() == two + first + 1);
  CHECK_EQ(at, first + second);
  // A length past the input is truncated.
  at = 0;
  CHECK(fc::read_string<5>({b, m - 1}, at).error() == fc::error::truncated);
  at = m;
  CHECK(fc::read_string<5>({b, m}, at).error() == fc::error::truncated);
}
