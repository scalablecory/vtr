// Addresses, field splitting and the exact value parsers.
#include <cstdint>
#include <string_view>

#include "helpers.hpp"
#include <vtr/nmea/fields.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::nmea;

namespace {
template <class T>
bool is_error(const field_value<T>& v, errc e) {
  return !v && v.error() == e;
}
template <class T>
bool is_empty(const field_value<T>& v) {
  return v && !*v;
}
decimal dec(std::string_view s) {
  const auto d = parse_decimal(s);
  return d && *d ? **d : decimal{-999, 99};
}
} // namespace

TEST_CASE("parse: a standard address splits into talker and type") {
  // Quectel LC29T(AA)&LC99T(IA) GNSS Protocol Specification V1.0, 2.2.7 example.
  nmea_test::line m("$GNZDA,051634.000,20,04,2022,,*49\r\n");
  REQUIRE(m.p.has_value());
  CHECK_EQ(m.p->talker, std::string_view("GN"));
  CHECK_EQ(m.p->type, std::string_view("ZDA"));
  CHECK(!m.p->proprietary);
  CHECK_EQ(m.p->fields.size(), 6u);
}

TEST_CASE("parse: an address starting with P is proprietary") {
  const auto p = parse(sentence{'$', "PSTMPPSDATA,1,2", true});
  REQUIRE(p.has_value());
  CHECK(p->proprietary);
  CHECK_EQ(p->manufacturer, std::string_view("STM"));
  CHECK_EQ(p->type, std::string_view("PPSDATA"));
  CHECK(p->talker.empty());
  // Five characters starting with P are still proprietary (Garmin's $PGRMZ).
  const auto g = parse(sentence{'$', "PGRMZ,93,f,3", true});
  REQUIRE(g.has_value());
  CHECK(g->proprietary);
  CHECK_EQ(g->manufacturer, std::string_view("GRM"));
  CHECK_EQ(g->type, std::string_view("Z"));
  // Just a manufacturer, no fields.
  const auto s = parse(sentence{'$', "PSTM", true});
  REQUIRE(s.has_value());
  CHECK(s->type.empty());
  CHECK_EQ(s->fields.size(), 0u);
}

TEST_CASE("parse: malformed addresses are rejected") {
  for (std::string_view body :
       {"", ",1,2", "GPRM,1", "GPRMCX,1", "gprmc,1", "GP-MC,1", "PST,1", "P,1", "GP MC,1"}) {
    const auto p = parse(sentence{'$', body, true});
    REQUIRE(!p.has_value());
    CHECK(p.error() == decode_error{errc::bad_address, decode_error::address_field});
  }
}

TEST_CASE("fields: empty fields are counted and kept") {
  const auto p = parse(sentence{'$', "GPXXX,a,,b,", true});
  REQUIRE(p.has_value());
  CHECK_EQ(p->fields.size(), 4u);
  CHECK_EQ(p->fields[0], std::string_view("a"));
  CHECK(p->fields[1].empty());
  CHECK_EQ(p->fields[2], std::string_view("b"));
  CHECK(p->fields[3].empty());
  CHECK(p->fields[4].empty()); // past the end
  const auto none = parse(sentence{'$', "GPXXX", true});
  CHECK_EQ(none->fields.size(), 0u);
  const auto one = parse(sentence{'$', "GPXXX,", true});
  CHECK_EQ(one->fields.size(), 1u);

  field_cursor c(p->fields);
  CHECK_EQ(c.next(), std::string_view("a"));
  CHECK(c.next().empty());
  CHECK_EQ(c.next(), std::string_view("b"));
  CHECK(c.next().empty());
  CHECK(!c.exhausted());
  CHECK(c.next().empty());
  CHECK(c.exhausted());
}

TEST_CASE("decimal: parses exactly, sign and fraction digits kept") {
  CHECK(dec("15.345") == (decimal{15345, 3}));
  CHECK(dec("-1.23") == (decimal{-123, 2}));
  CHECK(dec("545.4") == (decimal{5454, 1}));
  CHECK(dec("0.000") == (decimal{0, 3}));
  CHECK(dec("18000.00000") == (decimal{1800000000, 5}));
  CHECK(dec(".5") == (decimal{5, 1}));
  CHECK(dec("5.") == (decimal{5, 0}));
  CHECK(dec("007") == (decimal{7, 0}));
  CHECK(is_empty(parse_decimal("")));
}

TEST_CASE("decimal: malformed numbers are rejected") {
  for (std::string_view s : {"-", "10-", "+-10", "+10", "12..45", "12.3.4", " -1.23", "-3.33 ",
                             "-3. 33", "0 .0", ".", "-.", "1e5", "0x10", "--1"})
    CHECK(is_error(parse_decimal(s), errc::bad_value));
}

TEST_CASE("decimal: 18 digits fit, 19 are out of range") {
  CHECK(dec("999999999999999999") == (decimal{999'999'999'999'999'999, 0}));
  CHECK(dec("-0.99999999999999999") == (decimal{-99'999'999'999'999'999, 17}));
  CHECK(is_error(parse_decimal("9999999999999999999"), errc::out_of_range));
  CHECK(is_error(parse_decimal("1.000000000000000000"), errc::out_of_range));
}

TEST_CASE("decimal: rescaling is exact upward and rounds half away from zero downward") {
  CHECK_EQ(*(decimal{1235, 1}.at_scale(0)), 124);
  CHECK_EQ(*(decimal{1234, 1}.at_scale(0)), 123);
  CHECK_EQ(*(decimal{-1235, 1}.at_scale(0)), -124);
  CHECK_EQ(*(decimal{-1234, 1}.at_scale(0)), -123);
  CHECK_EQ(*(decimal{-1236, 1}.at_scale(0)), -124);
  CHECK_EQ(*(decimal{5, 1}.at_scale(0)), 1);
  CHECK_EQ(*(decimal{-5, 1}.at_scale(0)), -1);
  CHECK_EQ(*(decimal{4, 1}.at_scale(0)), 0);
  CHECK_EQ(*(decimal{15, 1}.at_scale(3)), 1500);
  CHECK_EQ(*(decimal{999'999'999'999'999'999, 18}.at_scale(0)), 1);
  CHECK(!(decimal{INT64_MAX / 10 + 1, 0}.at_scale(1)).has_value());
  CHECK(!(decimal{INT64_MIN / 10 - 1, 0}.at_scale(1)).has_value());
  CHECK(same_value(decimal{10, 1}, decimal{100, 2}));
  CHECK(!same_value(decimal{10, 1}, decimal{101, 2}));
  CHECK(!(decimal{10, 1} == decimal{100, 2}));
}

TEST_CASE("scientific: the exponent moves the scale, exactly") {
  CHECK(**parse_scientific("5.191e-09") == (decimal{5191, 12}));
  CHECK(**parse_scientific("1.5E-8") == (decimal{15, 9}));
  CHECK(**parse_scientific("2e3") == (decimal{2000, 0}));
  CHECK(**parse_scientific("2.25e+1") == (decimal{225, 1}));
  CHECK(**parse_scientific("-1.128e-08") == (decimal{-1128, 11}));
  CHECK(**parse_scientific("65473971.84") == (decimal{6547397184, 2}));
  CHECK(is_empty(parse_scientific("")));
  for (std::string_view s : {"e5", "5e", "5e-", "5e+", "5ee1", "5e1.0", "5e 1"})
    CHECK(is_error(parse_scientific(s), errc::bad_value));
  CHECK(is_error(parse_scientific("1e-19"), errc::out_of_range));
  CHECK(is_error(parse_scientific("1e19"), errc::out_of_range));
  CHECK(is_error(parse_scientific("1e1000"), errc::out_of_range));
  CHECK(**parse_scientific("1e-18") == (decimal{1, 18}));
  CHECK(**parse_scientific("9e18") == (decimal{9'000'000'000'000'000'000, 0}));
}

TEST_CASE("integers: digit limits, ranges and signs") {
  CHECK_EQ(**parse_uint("999999999", 999'999'999u), 999'999'999u);
  CHECK(is_error(parse_uint("1000000000", 999'999'999u), errc::out_of_range));
  CHECK(is_error(parse_uint("13", 12u), errc::out_of_range));
  CHECK(is_error(parse_uint("-1", 12u), errc::bad_value));
  CHECK(is_error(parse_uint("1a", 12u), errc::bad_value));
  CHECK(is_empty(parse_uint("", 12u)));
  CHECK_EQ(**parse_int("-1", -13, 13), -1);
  CHECK(is_error(parse_int("-14", -13, 13), errc::out_of_range));
  CHECK(is_error(parse_int("-", -13, 13), errc::bad_value));
  CHECK_EQ(**parse_uint64("1340164962"), 1'340'164'962u);
  CHECK(is_error(parse_uint64("1234567890123456789"), errc::out_of_range));
  CHECK_EQ(**parse_hex_digit("F"), 15);
  CHECK(is_error(parse_hex_digit("10"), errc::bad_value));
  CHECK_EQ(**parse_char("A", "AV"), 'A');
  CHECK(is_error(parse_char("X", "AV"), errc::bad_value));
  CHECK(is_error(parse_char("AV", "AV"), errc::bad_value));
}

TEST_CASE("time: hhmmss with 0 to 9 fraction digits, kept exact") {
  const auto t = **parse_time("123519");
  CHECK_EQ(t.hour, 12);
  CHECK_EQ(t.minute, 35);
  CHECK_EQ(t.second, 19);
  CHECK_EQ(t.fraction_digits, 0);
  CHECK_EQ(t.second_of_day(), 45319u);
  const auto u = **parse_time("213700.001");
  CHECK_EQ(u.fraction, 1u);
  CHECK_EQ(u.fraction_digits, 3);
  CHECK_EQ(u.nanoseconds(), 1'000'000u);
  CHECK_EQ((**parse_time("160012.71")).nanoseconds(), 710'000'000u);
  CHECK_EQ((**parse_time("000000.123456789")).nanoseconds(), 123'456'789u);
  CHECK(is_error(parse_time("000000.1234567890"), errc::out_of_range));
  // "1.0" and "1.00" are different representations of one instant.
  CHECK((**parse_time("000001.5")).nanoseconds() == (**parse_time("000001.500")).nanoseconds());
}

TEST_CASE("time: a leap second is second 60") {
  CHECK_EQ((**parse_time("235960")).second, 60);
  CHECK(is_error(parse_time("235961"), errc::out_of_range));
}

TEST_CASE("time: malformed and out-of-range times are rejected") {
  for (std::string_view s : {"2359", "foobar", "12351", "123519.", "123519,0", "12:35:19",
                             "1235190", "-12351", "123519.1a"})
    CHECK(is_error(parse_time(s), errc::bad_value));
  CHECK(is_error(parse_time("240000"), errc::out_of_range));
  CHECK(is_error(parse_time("236000"), errc::out_of_range));
  CHECK(is_empty(parse_time("")));
}

TEST_CASE("date: ddmmyy, checked against the month, century left open") {
  const auto d = **parse_short_date("230394");
  CHECK(d == (short_date{23, 3, 94}));
  CHECK(d.in_century_from(1980) == (civil_date{1994, 3, 23}));
  CHECK(d.in_century_from(2000) == (civil_date{2094, 3, 23}));
  CHECK((short_date{1, 1, 80}).in_century_from(1980) == (civil_date{1980, 1, 1}));
  CHECK((short_date{1, 1, 79}).in_century_from(1980) == (civil_date{2079, 1, 1}));
  CHECK((short_date{1, 1, 37}).in_century_from(1980) == (civil_date{2037, 1, 1}));
  CHECK((short_date{1, 1, 0}).in_century_from(2026) == (civil_date{2100, 1, 1}));
  CHECK((short_date{1, 1, 26}).in_century_from(2026) == (civil_date{2026, 1, 1}));
  CHECK(parse_short_date("290224").has_value());
  CHECK(is_error(parse_short_date("290223"), errc::out_of_range));
  CHECK(is_error(parse_short_date("310494"), errc::out_of_range));
  CHECK(is_error(parse_short_date("000194"), errc::out_of_range));
  CHECK(is_error(parse_short_date("011394"), errc::out_of_range));
  CHECK(is_error(parse_short_date("3112"), errc::bad_value));
  CHECK(is_error(parse_short_date("31129a"), errc::bad_value));
  CHECK(is_empty(parse_short_date("")));
}

TEST_CASE("coordinate: degrees and decimal minutes kept exact, hemisphere signed") {
  const auto lat = **parse_coordinate("4807.038", "N", false);
  CHECK(!lat.negative);
  CHECK_EQ(lat.degrees, 48);
  CHECK(lat.minutes == (decimal{7038, 3}));
  CHECK_EQ(lat.nanodegrees(), 48'117'300'000);
  const auto lon = **parse_coordinate("01131.000", "W", true);
  CHECK(lon.negative);
  CHECK_EQ(lon.degrees, 11);
  CHECK_EQ(lon.nanodegrees(), -11'516'666'667); // 31/60 rounded half away from zero
  const auto fine = **parse_coordinate("3149.332411", "S", false);
  CHECK_EQ(fine.nanodegrees(), -31'822'206'850);
  // More than nine minute digits: still one rounding.
  const auto many = **parse_coordinate("0000.00000003000000", "N", false);
  CHECK_EQ(many.nanodegrees(), 1); // 3e-8 minutes = 0.5e-9 degrees, rounds away from zero
  const auto below = **parse_coordinate("0000.00000002999999", "N", false);
  CHECK_EQ(below.nanodegrees(), 0);
  CHECK_EQ((**parse_coordinate("0000.000000030", "S", false)).nanodegrees(), -1);
  CHECK_EQ((**parse_coordinate("0000.000000029", "S", false)).nanodegrees(), 0);
  const auto pole = **parse_coordinate("9000.000", "S", false);
  CHECK_EQ(pole.nanodegrees(), -90'000'000'000);
  CHECK_EQ((**parse_coordinate("18000", "E", true)).nanodegrees(), 180'000'000'000);
}

TEST_CASE("coordinate: malformed and out-of-range values are rejected") {
  CHECK(is_empty(parse_coordinate("", "", false)));
  CHECK(is_error(parse_coordinate("4807.038", "", false), errc::bad_value));
  CHECK(is_error(parse_coordinate("", "N", false), errc::bad_value));
  CHECK(is_error(parse_coordinate("4807.038", "E", false), errc::bad_value));
  CHECK(is_error(parse_coordinate("01131.000", "N", true), errc::bad_value));
  CHECK(is_error(parse_coordinate("4807.038", "NN", false), errc::bad_value));
  CHECK(is_error(parse_coordinate("48.07038", "N", false), errc::bad_value)); // degrees form
  CHECK(is_error(parse_coordinate("807.038", "N", false), errc::bad_value));
  CHECK(is_error(parse_coordinate("1131.000", "E", true), errc::bad_value));
  CHECK(is_error(parse_coordinate("-807.03", "N", false), errc::bad_value));
  CHECK(is_error(parse_coordinate("4860.000", "N", false), errc::out_of_range));
  CHECK(is_error(parse_coordinate("9100.000", "N", false), errc::out_of_range));
  CHECK(is_error(parse_coordinate("9000.001", "N", false), errc::out_of_range));
  CHECK(is_error(parse_coordinate("18000.001", "E", true), errc::out_of_range));
  CHECK(is_error(parse_coordinate("4807.0.38", "N", false), errc::bad_value));
}

TEST_CASE("field_reader: the first error is kept with its field index") {
  const auto p = parse(sentence{'$', "GPXXX,1,x,y", true});
  field_reader r(p->fields);
  CHECK_EQ(*r.next(parse_uint, 9u), 1u);
  CHECK(!r.next(parse_uint, 9u).has_value());
  CHECK(!r.next(parse_uint, 9u).has_value());
  REQUIRE(!r.ok());
  CHECK(*r.error() == (decode_error{errc::bad_value, 1}));
  CHECK(!r.result(0).has_value());
}

TEST_CASE("fields: each decoding error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(errc::bad_address, errc::out_of_range), "");
}
