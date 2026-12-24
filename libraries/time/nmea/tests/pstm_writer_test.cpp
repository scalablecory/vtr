// ST PSTM messages of the LC99T and the sentence writer. The PSTM examples are from the
// Quectel LC29T(AA)&LC99T(IA) GNSS Protocol Specification V1.0 ([PS], section given with
// each), used as data; the writer must reproduce the command examples byte for byte.
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#define NMEA_SUITE "nmea"
#include "helpers.hpp"
#include "nmea_other_types.hpp"
#include <vtr/nmea/nmea.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::nmea;

namespace {
constexpr std::string_view ppsdata_example =
    "$PSTMPPSDATA,1,1,1,0,1,0,0.500000,0,350,305,357,841,0,0,0,10,22667,32,3,15,18,0,0,0,"
    "5.191e-09,65473971.84,26000005.36,4*24\r\n";

using nmea_test::decode;
using buffer = std::array<char, 128>;
} // namespace

TEST_CASE("PSTMPPSDATA: the example decodes field by field [PS 2.3.8]") {
  const auto d = decode<pstm_ppsdata>(ppsdata_example, decode_pstm_ppsdata);
  REQUIRE(d.has_value());
  CHECK_EQ(*d->on_off, 1);
  CHECK_EQ(*d->pps_valid, 1);
  CHECK_EQ(*d->sync_valid, 1);
  CHECK_EQ(*d->out_mode, 0);
  CHECK_EQ(*d->ref_time, 1);
  CHECK_EQ(*d->ref_constellation, 0);
  CHECK(*d->pulse_duration_s == (decimal{500000, 6}));
  CHECK(*d->pulse_delay_ns == (decimal{0, 0}));
  CHECK(*d->gps_delay_ns == (decimal{350, 0}));
  CHECK(*d->glonass_delay_ns == (decimal{305, 0}));
  CHECK(*d->bds_delay_ns == (decimal{357, 0}));
  CHECK(*d->galileo_delay_ns == (decimal{841, 0}));
  CHECK_EQ(*d->inverted_polarity, 0);
  CHECK_EQ(*d->fix_condition, 0);
  CHECK_EQ(*d->satellite_threshold, 0);
  CHECK_EQ(*d->elevation_mask_deg, 10);
  CHECK_EQ(*d->constellation_mask, 22667u);
  CHECK_EQ(*d->ref_second, 32u);
  CHECK_EQ(*d->fix_status, 3);
  CHECK_EQ(*d->used_satellites, 15);
  CHECK_EQ(*d->gps_utc_delta_s, 18);
  CHECK(*d->quantization_error_s == (decimal{5191, 12}));
  CHECK_EQ(*d->quantization_error_s->at_scale(15), 5'191'000); // femtoseconds
  CHECK(*d->pps_clock_hz == (decimal{6547397184, 2}));
  CHECK(*d->tcxo_clock_hz == (decimal{2600000536, 2}));
  CHECK_EQ(*d->bds_utc_delta_s, 4);
}

TEST_CASE("PSTMPPSDATA: a skipped second decodes; nothing assumes consecutive RefSec") {
  // Quectel forum thread 55938: RefSec jumps by 2 when a message is missing.
  const auto a = decode<pstm_ppsdata>(ppsdata_example, decode_pstm_ppsdata);
  const auto b = decode<pstm_ppsdata>(
      "$PSTMPPSDATA,1,1,1,0,1,0,0.500000,0,350,305,357,841,0,0,0,10,22667,34,3,15,18,0,0,0,"
      "1.128e-08,65473971.84,26000005.36,4*25\r\n",
      decode_pstm_ppsdata);
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  CHECK_EQ(*b->ref_second - *a->ref_second, 2u);
  CHECK(*b->quantization_error_s == (decimal{1128, 11}));
}

TEST_CASE("PSTMPPSDATA: without the last field, with too few, with a bad value") {
  CHECK(decode<pstm_ppsdata>("$PSTMPPSDATA,,,,,,,,,,,,,,,,,,,,,,,,,,,*75\r\n", decode_pstm_ppsdata)
            .has_value()); // 27 empty fields: everything absent
  const auto few =
      decode<pstm_ppsdata>("$PSTMPPSDATA,,,,,,,,,,,,,,,,,,,,,,,,,,*59\r\n", decode_pstm_ppsdata);
  REQUIRE(!few.has_value());
  CHECK(few.error() == (decode_error{errc::too_few_fields, 26}));
  const auto bad =
      decode<pstm_ppsdata>("$PSTMPPSDATA,2,,,,,,,,,,,,,,,,,,,,,,,,,,*47\r\n", decode_pstm_ppsdata);
  REQUIRE(!bad.has_value());
  CHECK(bad.error() == (decode_error{errc::out_of_range, 0}));
  const auto sci = decode<pstm_ppsdata>("$PSTMPPSDATA,,,,,,,,,,,,,,,,,,,,,,,,,5.1e,,*3A\r\n",
                                        decode_pstm_ppsdata);
  REQUIRE(!sci.has_value());
  CHECK(sci.error() == (decode_error{errc::bad_value, 24}));
  CHECK(!decode<pstm_ppsdata>("$PSTMUTC,040242.000,25062022,1340164962,18,2*5A\r\n",
                              decode_pstm_ppsdata)
             .has_value());
}

TEST_CASE("PSTMUTC: the example; the time stamp counts UTC seconds from 1980-01-06 [PS 2.3.14]") {
  const auto u =
      decode<pstm_utc>("$PSTMUTC,040242.000,25062022,1340164962,18,2*5A\r\n", decode_pstm_utc);
  REQUIRE(u.has_value());
  CHECK(*u->time == (utc_time{4, 2, 42, 3, 0}));
  CHECK(*u->date == (civil_date{2022, 6, 25}));
  CHECK_EQ(*u->gps_utc_leap_s, 18);
  CHECK_EQ(*u->leap_validity, 2);
  // 2022-06-25 is 15,511 days after 1980-01-06: the stamp is the UTC clock reading, with
  // no leap seconds counted.
  CHECK_EQ(*u->timestamp_s, 15'511ull * 86'400 + 4 * 3600 + 2 * 60 + 42);
  CHECK(!decode<pstm_utc>("$PSTMUTC,040242.000,31062022,1340164962,18,2*5F\r\n", decode_pstm_utc)
             .has_value());
  CHECK(!decode<pstm_utc>("$PSTMUTC,040242.000,250622,1340164962,18,2*58\r\n", decode_pstm_utc)
             .has_value());
}

TEST_CASE("PSTMPOSHOLD: the example [PS 2.3.9]") {
  const auto h = decode<pstm_poshold>("$PSTMPOSHOLD,0,3149.332411,N,11706.944452,E,071.24*4E\r\n",
                                      decode_pstm_poshold);
  REQUIRE(h.has_value());
  CHECK_EQ(*h->on_off, 0);
  CHECK_EQ(h->latitude->degrees, 31);
  CHECK(h->latitude->minutes == (decimal{49332411, 6}));
  CHECK_EQ(h->longitude->degrees, 117);
  CHECK(*h->altitude_m == (decimal{7124, 2}));
}

TEST_CASE("PSTMPPS replies: OK with the command type, and ERROR") {
  const auto ok = decode<pstm_pps_reply>("$PSTMPPSOK,2,1*4E\r\n", decode_pstm_pps_reply);
  REQUIRE(ok.has_value());
  CHECK(ok->ok);
  CHECK_EQ(*ok->cmd_type, 1);
  const auto err = decode<pstm_pps_reply>("$PSTMPPSERROR*11\r\n", decode_pstm_pps_reply);
  REQUIRE(err.has_value());
  CHECK(!err->ok);
  CHECK(!decode<pstm_pps_reply>("$PSTMSAVEPAROK*5C\r\n", decode_pstm_pps_reply).has_value());
}

TEST_CASE("proprietary: any $P sentence is readable generically") {
  nmea_test::line l("$PSTMSAVEPAROK*5C\r\n");
  REQUIRE(l.p.has_value());
  const auto g = as_proprietary(*l.p);
  REQUIRE(g.has_value());
  CHECK_EQ(g->manufacturer, std::string_view("STM"));
  CHECK_EQ(g->type, std::string_view("SAVEPAROK"));
  CHECK_EQ(g->fields.size(), 0u);
  nmea_test::line s("$GPGSV,4,4,13*7B\r\n");
  CHECK(!as_proprietary(*s.p).has_value());
}

TEST_CASE("PSTM commands: the specification's examples, byte for byte [PS 2.3.5 to 2.3.7]") {
  buffer b;
  auto w = [&](auto r) { return r ? std::string(*r) : std::string("error"); };
  CHECK_EQ(w(write_pstm_savepar(b)), std::string("$PSTMSAVEPAR*58\r\n"));
  CHECK_EQ(w(write_pstm_restorepar(b)), std::string("$PSTMRESTOREPAR*11\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::on_off, 1u)),
           std::string("$PSTMPPS,2,1,1*57\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::out_mode, 0u)),
           std::string("$PSTMPPS,2,2,0*55\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::reference_time, 1u)),
           std::string("$PSTMPPS,2,19,1*6E\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::pulse_delay, 10)),
           std::string("$PSTMPPS,2,4,10*62\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::constellation_rf_delay, 0u, 350u)),
           std::string("$PSTMPPS,2,20,0,350*7F\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::pulse_duration, decimal{5, 1})),
           std::string("$PSTMPPS,2,5,0.5*49\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::pulse_polarity, 0u)),
           std::string("$PSTMPPS,2,6,0*51\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::pulse_data, 0u, 1u, 10u, decimal{5, 1}, 0u)),
           std::string("$PSTMPPS,2,7,0,1,10,0.5,0*7B\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::fix_condition, 1u)),
           std::string("$PSTMPPS,2,8,1*5E\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::sat_threshold, 5u)),
           std::string("$PSTMPPS,2,9,5*5B\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::elevation_mask, 10u)),
           std::string("$PSTMPPS,2,10,10*57\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::constellation_mask, 22667u)),
           std::string("$PSTMPPS,2,11,22667*60\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::timing_data, 0u, 0u, 10u, 22667u)),
           std::string("$PSTMPPS,2,12,0,0,10,22667*4E\r\n"));
  CHECK_EQ(
      w(write_pstm_pps_set(b, pstm_pps_cmd::position_hold_data, 1u, std::string_view("3149.339242"),
                           'N', std::string_view("11706.952207"), 'E', decimal{401, 2})),
      std::string("$PSTMPPS,2,13,1,3149.339242,N,11706.952207,E,4.01*60\r\n"));
  CHECK_EQ(
      w(write_pstm_pps_set(b, pstm_pps_cmd::position_hold_data, 1u, std::string_view("3149.339242"),
                           'N', std::string_view("11706.952207"), 'E', std::string_view("004.01"))),
      std::string("$PSTMPPS,2,13,1,3149.339242,N,11706.952207,E,004.01*60\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::auto_hold_samples, 3600u)),
           std::string("$PSTMPPS,2,14,3600*57\r\n"));
  CHECK_EQ(w(write_pstm_pps_set(b, pstm_pps_cmd::traim, 1u, std::string_view("1.5E-8"))),
           std::string("$PSTMPPS,2,15,1,1.5E-8*34\r\n"));
  CHECK_EQ(w(write_pstm_pps_get(b, pstm_pps_cmd::pulse_data)), std::string("$PSTMPPS,1,7*4F\r\n"));
}

TEST_CASE("PSTM commands: message enables as the specification gives them") {
  buffer b;
  auto w = [&](auto r) { return r ? std::string(*r) : std::string("error"); };
  CHECK_EQ(w(write_pstm_output(b, pstm_output::ppsdata, true)),
           std::string("$PSTMSETPAR,32,3,0,1,0x200000*4E\r\n"));
  CHECK_EQ(w(write_pstm_output(b, pstm_output::ppsdata, false)),
           std::string("$PSTMSETPAR,32,3,0,2,0x200000*4D\r\n"));
  CHECK_EQ(w(write_pstm_output(b, pstm_output::poshold, true)),
           std::string("$PSTMSETPAR,32,3,0,1,0x4000000*78\r\n"));
  CHECK_EQ(w(write_pstm_output(b, pstm_output::poshold, false)),
           std::string("$PSTMSETPAR,32,3,0,2,0x4000000*7B\r\n"));
  CHECK_EQ(w(write_pstm_output(b, pstm_output::utc, true)),
           std::string("$PSTMSETPAR,32,6,0,1,0x4*7D\r\n"));
  CHECK_EQ(w(write_pstm_output(b, pstm_output::utc, false)),
           std::string("$PSTMSETPAR,32,6,0,2,0x4*7E\r\n"));
  CHECK_EQ(w(write_pstm_output(b, pstm_output::rmc, true)),
           std::string("$PSTMSETPAR,32,3,0,1,0x40*48\r\n"));
  CHECK_EQ(w(write_pstm_output(b, pstm_output::gga, false)),
           std::string("$PSTMSETPAR,32,3,0,2,0x2*7D\r\n"));
  CHECK_EQ(w(write_pstm_output(b, pstm_output::gsv, true)),
           std::string("$PSTMSETPAR,32,3,0,1,0x80000*74\r\n"));
  CHECK_EQ(w(write_pstm_output(b, pstm_output::gsa, true)),
           std::string("$PSTMSETPAR,32,3,0,1,0x4*78\r\n"));
  CHECK_EQ(w(write_pstm_output(b, pstm_output::vtg, false)),
           std::string("$PSTMSETPAR,32,3,0,2,0x10*4E\r\n"));
  CHECK_EQ(w(write_pstm_output(b, pstm_output::gll, true)),
           std::string("$PSTMSETPAR,32,3,0,1,0x100000*4D\r\n"));
}

TEST_CASE("writer: a sentence fills its buffer exactly, one byte more is refused") {
  std::array<char, standard_max_length> b{};
  writer w(b);
  w.address("PVTRX");
  // "$PVTRX" (6) + "," + 70 characters (71) + "*hh\r\n" (5) = 82.
  w.field(
      std::string_view("0123456789012345678901234567890123456789012345678901234567890123456789"));
  const auto s = w.finish();
  REQUIRE(s.has_value());
  CHECK_EQ(s->size(), 82u);
  framer f;
  const auto r = f.feed(*s);
  CHECK(r.what == event::sentence);

  writer v(b);
  v.address("PVTRX");
  v.field(
      std::string_view("01234567890123456789012345678901234567890123456789012345678901234567890"));
  CHECK(!v.ok());
  CHECK(v.finish().error() == write_error::no_space);
  std::array<char, 6> tiny{};
  writer t(tiny);
  t.address("GPRMC");
  CHECK(t.finish().error() == write_error::no_space);
}

TEST_CASE("writer: characters that would break framing are refused") {
  for (char bad : {',', '*', '$', '!', '\r', '\n', '\0', '\\', '~', '\x80'}) {
    buffer b;
    writer w(b);
    std::string text = "ab";
    text += bad;
    w.address("PVTRX").field(std::string_view(text));
    CHECK(w.finish().error() == write_error::invalid_character);
  }
  buffer b;
  CHECK(writer(b).address("gprmc").finish().error() == write_error::bad_address);
  CHECK(writer(b).address("").finish().error() == write_error::bad_address);
  CHECK(writer(b).address("PVTRX").address("PVTRX").finish().error() == write_error::bad_address);
  CHECK(writer(b).field(1u).finish().error() == write_error::bad_address);
  CHECK(writer(b).finish().error() == write_error::bad_address);
  CHECK(writer(b, '#').address("PVTRX").finish().error() == write_error::bad_start);
}

TEST_CASE("writer: numbers, decimals, times and hex are formatted exactly") {
  std::array<char, 256> b;
  writer w(b);
  w.address("PVTRX")
      .field(decimal{-5, 2})
      .field(decimal{INT64_MIN, 0})
      .field(decimal{123, 0})
      .field(decimal{7, 18})
      .field(std::int64_t{INT64_MIN})
      .field(std::uint64_t{UINT64_MAX})
      .field(utc_time{23, 59, 60, 3, 7})
      .field(utc_time{0, 0, 0, 0, 0})
      .field(hex_field{0})
      .field(hex_field{0xABCDEF})
      .field_empty()
      .field('A');
  const auto s = w.finish();
  REQUIRE(s.has_value());
  CHECK(s->starts_with("$PVTRX,-0.05,-9223372036854775808,123,0.000000000000000007,"
                       "-9223372036854775808,18446744073709551615,235960.007,000000,0x0,"
                       "0xABCDEF,,A*"));
  CHECK(writer(b).address("PVTRX").field(decimal{1, 19}).finish().error() ==
        write_error::bad_value);
  CHECK(writer(b).address("PVTRX").field(utc_time{24, 0, 0, 0, 0}).finish().error() ==
        write_error::bad_value);
  CHECK(writer(b).address("PVTRX").field(utc_time{0, 0, 0, 2, 100}).finish().error() ==
        write_error::bad_value);
}

TEST_CASE("writer: finish is idempotent and nothing can be added after it") {
  buffer b;
  writer w(b);
  w.address("PVTRX").field(1u);
  const auto a = w.finish();
  REQUIRE(a.has_value());
  const std::string first(*a);
  CHECK_EQ(std::string(*w.finish()), first);
  w.field(2u);
  CHECK(!w.ok());
}

TEST_CASE("writer: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(write_error::no_space, write_error::bad_value), "");
}

TEST_CASE("round trip: writer to framer to decoder gives back the values") {
  buffer b;
  writer w(b);
  const utc_time t{12, 35, 19, 2, 50};
  w.address("GNRMC")
      .field(t)
      .field('A')
      .field(std::string_view("4807.038"))
      .field('N')
      .field(std::string_view("01131.000"))
      .field('E')
      .field(decimal{224, 1})
      .field(decimal{844, 1})
      .field(std::string_view("230394"))
      .field(decimal{31, 1})
      .field('W')
      .field('A');
  const auto s = w.finish();
  REQUIRE(s.has_value());
  nmea_test::line l(*s);
  REQUIRE(l.framed);
  const auto r = decode_rmc(*l.p);
  REQUIRE(r.has_value());
  CHECK(*r->time == t);
  CHECK(r->fix_ok());
  CHECK_EQ(r->latitude->nanodegrees(), 48'117'300'000);
  CHECK(*r->magnetic_variation == (decimal{-31, 1}));
  CHECK(*r->date == (short_date{23, 3, 94}));

  // A GPSDO sentence of its own, decoded generically.
  writer g(b);
  g.address("PVTRS").field(std::uint32_t{1}).field(decimal{-1234, 3}).field_empty();
  const auto gs = g.finish();
  REQUIRE(gs.has_value());
  nmea_test::line m(*gs);
  REQUIRE(m.p.has_value());
  const auto pr = as_proprietary(*m.p);
  REQUIRE(pr.has_value());
  CHECK_EQ(pr->manufacturer, std::string_view("VTR"));
  CHECK_EQ(pr->fields.size(), 3u);
  CHECK(**parse_decimal(pr->fields[1]) == (decimal{-1234, 3}));
  CHECK(pr->fields[2].empty());
}
