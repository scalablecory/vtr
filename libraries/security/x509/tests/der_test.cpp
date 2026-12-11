// The strict DER reader (X.690 section 10): lengths, tags, the typed reads and the RFC 5280
// time forms, each rule with an accepted and a refused encoding.
#include <cstdint>
#include <initializer_list>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/der.hpp>

using namespace vtr::x509;
using der::reader;

namespace {

std::vector<std::byte> b(std::initializer_list<int> v) {
  std::vector<std::byte> out;
  for (int x : v)
    out.push_back(static_cast<std::byte>(x));
  return out;
}

std::vector<std::byte> s(std::uint8_t tag, std::string_view text) {
  std::vector<std::byte> out{std::byte{tag}, static_cast<std::byte>(text.size())};
  for (char c : text)
    out.push_back(static_cast<std::byte>(c));
  return out;
}

error err_of(auto r) { return r ? static_cast<error>(255) : r.error(); }

der::seconds time_of(std::uint8_t tag, std::string_view text) {
  const auto in = s(tag, text);
  auto t = reader{in}.time();
  return t ? *t : -1;
}

error time_error(std::uint8_t tag, std::string_view text) {
  const auto in = s(tag, text);
  return err_of(reader{in}.time());
}

} // namespace

TEST_CASE("der: short and long length forms") {
  const auto short_form = b({0x04, 0x02, 0xaa, 0xbb});
  auto e = reader{short_form}.next();
  REQUIRE(e.has_value());
  CHECK_EQ(e->tag, 0x04);
  CHECK_EQ(e->content.size(), 2u);
  CHECK_EQ(e->encoding.size(), 4u);
  std::vector<std::byte> long_form = b({0x04, 0x81, 0x80});
  long_form.resize(3 + 0x80);
  auto l = reader{long_form}.next();
  REQUIRE(l.has_value());
  CHECK_EQ(l->content.size(), 0x80u);
}

TEST_CASE("der: non-minimal lengths are refused") {
  CHECK_EQ(err_of(reader{b({0x04, 0x81, 0x05, 1, 2, 3, 4, 5})}.next()), error::bad_length);
  std::vector<std::byte> leading_zero = b({0x04, 0x82, 0x00, 0x80});
  leading_zero.resize(4 + 0x80);
  CHECK_EQ(err_of(reader{leading_zero}.next()), error::bad_length);
}

TEST_CASE("der: indefinite and oversized lengths are refused") {
  CHECK_EQ(err_of(reader{b({0x30, 0x80, 0x00, 0x00})}.next()), error::bad_length);
  CHECK_EQ(err_of(reader{b({0x04, 0x85, 1, 0, 0, 0, 0})}.next()), error::bad_length);
  CHECK_EQ(err_of(reader{b({0x04, 0xff})}.next()), error::bad_length);
}

TEST_CASE("der: an element past its container is truncated") {
  CHECK_EQ(err_of(reader{b({0x04, 0x03, 1, 2})}.next()), error::truncated);
  CHECK_EQ(err_of(reader{b({0x04})}.next()), error::truncated);
  CHECK_EQ(err_of(reader{b({0x04, 0x82, 0x01})}.next()), error::truncated);
  CHECK_EQ(err_of(reader{}.next()), error::truncated);
}

TEST_CASE("der: the high-tag-number form is refused") {
  CHECK_EQ(err_of(reader{b({0x1f, 0x81, 0x00, 0x00})}.next()), error::bad_tag);
  CHECK_EQ(err_of(reader{b({0xbf, 0x20, 0x00})}.next()), error::bad_tag);
}

TEST_CASE("der: read, enter and finish check tags and trailing data") {
  const auto in = b({0x30, 0x03, 0x02, 0x01, 0x05, 0x05, 0x00});
  reader r{in};
  CHECK_EQ(err_of(r.read(0x31)), error::unexpected_tag);
  auto inner = r.enter(0x30);
  REQUIRE(inner.has_value());
  CHECK_EQ(err_of(r.finish()), error::trailing_data);
  auto n = inner->integer();
  REQUIRE(n.has_value());
  CHECK(inner->finish().has_value());
  CHECK(r.null().has_value());
  CHECK(r.finish().has_value());
  // A primitive tag cannot be entered.
  CHECK_EQ(err_of(reader{b({0x04, 0x00})}.enter(0x04)), error::bad_tag);
  // A constructed form of a primitive type does not match its tag.
  CHECK_EQ(err_of(reader{b({0x24, 0x00})}.octets()), error::unexpected_tag);
}

TEST_CASE("der: integer encodings must be minimal and non-empty") {
  CHECK_EQ(err_of(reader{b({0x02, 0x00})}.integer()), error::bad_integer);
  CHECK_EQ(err_of(reader{b({0x02, 0x02, 0x00, 0x7f})}.integer()), error::bad_integer);
  CHECK_EQ(err_of(reader{b({0x02, 0x02, 0xff, 0x80})}.integer()), error::bad_integer);
  CHECK(reader{b({0x02, 0x02, 0x00, 0x80})}.integer().has_value());
  CHECK(reader{b({0x02, 0x02, 0xff, 0x7f})}.integer().has_value());
  CHECK(reader{b({0x02, 0x01, 0x00})}.integer().has_value());
}

TEST_CASE("der: to_u64 takes non-negative values that fit") {
  CHECK_EQ(*der::to_u64(b({0x7f})), 127u);
  CHECK_EQ(*der::to_u64(b({0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff})),
           0xffffffffffffffffu);
  CHECK_EQ(err_of(der::to_u64(b({0x80}))), error::bad_integer);
  CHECK_EQ(err_of(der::to_u64(b({0x01, 0, 0, 0, 0, 0, 0, 0, 0}))), error::bad_integer);
}

TEST_CASE("der: booleans are 0x00 or 0xff") {
  CHECK_EQ(*reader{b({0x01, 0x01, 0xff})}.boolean(), true);
  CHECK_EQ(*reader{b({0x01, 0x01, 0x00})}.boolean(), false);
  CHECK_EQ(err_of(reader{b({0x01, 0x01, 0x01})}.boolean()), error::bad_boolean);
  CHECK_EQ(err_of(reader{b({0x01, 0x02, 0xff, 0xff})}.boolean()), error::bad_boolean);
  CHECK_EQ(err_of(reader{b({0x01, 0x00})}.boolean()), error::bad_boolean);
}

TEST_CASE("der: null has no content") {
  CHECK(reader{b({0x05, 0x00})}.null().has_value());
  CHECK_EQ(err_of(reader{b({0x05, 0x01, 0x00})}.null()), error::bad_length);
}

TEST_CASE("der: object identifiers are minimal and terminated") {
  CHECK(reader{b({0x06, 0x03, 0x55, 0x1d, 0x13})}.oid().has_value());
  CHECK(reader{b({0x06, 0x02, 0x81, 0x00})}.oid().has_value());
  CHECK_EQ(err_of(reader{b({0x06, 0x00})}.oid()), error::bad_oid);
  CHECK_EQ(err_of(reader{b({0x06, 0x02, 0x80, 0x01})}.oid()), error::bad_oid);
  CHECK_EQ(err_of(reader{b({0x06, 0x03, 0x55, 0x80, 0x01})}.oid()), error::bad_oid);
  CHECK_EQ(err_of(reader{b({0x06, 0x02, 0x55, 0x81})}.oid()), error::bad_oid);
}

TEST_CASE("der: bit strings have zero unused bits of at most 7") {
  auto ok = reader{b({0x03, 0x02, 0x07, 0x80})}.bits();
  REQUIRE(ok.has_value());
  CHECK_EQ(ok->unused_bits, 7);
  CHECK_EQ(ok->data.size(), 1u);
  CHECK(reader{b({0x03, 0x01, 0x00})}.bits().has_value());
  CHECK_EQ(err_of(reader{b({0x03, 0x00})}.bits()), error::bad_bit_string);
  CHECK_EQ(err_of(reader{b({0x03, 0x02, 0x08, 0x00})}.bits()), error::bad_bit_string);
  CHECK_EQ(err_of(reader{b({0x03, 0x01, 0x01})}.bits()), error::bad_bit_string);
  CHECK_EQ(err_of(reader{b({0x03, 0x02, 0x01, 0x81})}.bits()), error::bad_bit_string);
}

TEST_CASE("der: days from civil dates") {
  CHECK_EQ(der::days_from_civil(1970, 1, 1), 0);
  CHECK_EQ(der::days_from_civil(2026, 6, 1) * 86400, 1780272000);
  CHECK_EQ(der::days_from_civil(1969, 12, 31), -1);
  CHECK_EQ(der::days_from_civil(2000, 3, 1) - der::days_from_civil(2000, 2, 28), 2);
}

TEST_CASE("der: UTCTime years before 50 are 20YY, from 50 19YY") {
  CHECK_EQ(time_of(0x17, "490101000000Z"), der::days_from_civil(2049, 1, 1) * 86400);
  CHECK_EQ(time_of(0x17, "500101000000Z"), der::days_from_civil(1950, 1, 1) * 86400);
  CHECK_EQ(time_of(0x17, "991231235959Z"), der::days_from_civil(2000, 1, 1) * 86400 - 1);
  CHECK_EQ(time_of(0x17, "260601123456Z"),
           der::days_from_civil(2026, 6, 1) * 86400 + 12 * 3600 + 34 * 60 + 56);
}

TEST_CASE("der: GeneralizedTime with four-digit years") {
  CHECK_EQ(time_of(0x18, "20500101000000Z"), der::days_from_civil(2050, 1, 1) * 86400);
  CHECK_EQ(time_of(0x18, "99991231235959Z"), der::days_from_civil(10000, 1, 1) * 86400 - 1);
  CHECK_EQ(time_of(0x18, "00000101000000Z"), der::days_from_civil(0, 1, 1) * 86400);
}

TEST_CASE("der: times must end in Z with seconds and no fraction") {
  CHECK_EQ(time_error(0x17, "4901010000Z"), error::bad_time);
  CHECK_EQ(time_error(0x17, "490101000000+0000"), error::bad_time);
  CHECK_EQ(time_error(0x17, "4901010000000"), error::bad_time);
  CHECK_EQ(time_error(0x18, "20500101000000.5Z"), error::bad_time);
  CHECK_EQ(time_error(0x18, "205001010000Z"), error::bad_time);
  CHECK_EQ(time_error(0x18, "20500101000000"), error::bad_time);
}

TEST_CASE("der: impossible dates and times are refused") {
  CHECK_EQ(time_error(0x17, "490229000000Z"), error::bad_time);
  CHECK(time_of(0x17, "480229000000Z") > 0);
  CHECK(time_of(0x18, "20000229000000Z") > 0);
  CHECK_EQ(time_error(0x18, "21000229000000Z"), error::bad_time);
  CHECK_EQ(time_error(0x17, "491301000000Z"), error::bad_time);
  CHECK_EQ(time_error(0x17, "490001000000Z"), error::bad_time);
  CHECK_EQ(time_error(0x17, "490100000000Z"), error::bad_time);
  CHECK_EQ(time_error(0x17, "490431000000Z"), error::bad_time);
  CHECK_EQ(time_error(0x17, "490101240000Z"), error::bad_time);
  CHECK_EQ(time_error(0x17, "490101006000Z"), error::bad_time);
  CHECK_EQ(time_error(0x17, "490101000060Z"), error::bad_time);
  CHECK_EQ(time_error(0x17, "49010100000aZ"), error::bad_time);
  CHECK_EQ(time_error(0x17, "4-0101000000Z"), error::bad_time);
}

TEST_CASE("der: time reads only the two time types") {
  CHECK_EQ(time_error(0x04, "490101000000Z"), error::unexpected_tag);
  CHECK_EQ(err_of(reader{}.time()), error::truncated);
}
