// Standard sentences: real samples (provenance with each) and every malformed case the
// decoders reject.
//
// Sources, used as data only:
// [DP] Dale DePriest, "NMEA data", gpsinformation.org (the GGA, RMC, GSA and GSV examples).
// [PS] Quectel LC29T(AA)&LC99T(IA) GNSS Protocol Specification V1.0, 2023-02-09: the
//      receiver on the GPSDO HAT; its examples in 2.2.1 to 2.2.7.
// [NV] NovAtel OEM7 Commands and Logs Reference (GPZDA, GPGNS examples).
// [MM] minmea's GBS test vector (the idea of negative error values; the sentence is a
//      widely published NovAtel GPGBS example).
// Other lines are constructed for one case each; their checksums are computed.
#include <cstdint>
#include <string_view>

#include "helpers.hpp"
#include <vtr/nmea/sentences.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::nmea;

namespace {
#define DECODE(T, text) nmea_test::decode<T>(text, [](const parsed& p) { return decode_##T(p); })

bool fails(const auto& r, errc e, std::uint8_t field) {
  return !r.has_value() && r.error() == decode_error{e, field};
}
} // namespace

TEST_CASE("RMC: the reference example [DP]") {
  const auto r =
      DECODE(rmc, "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A\r\n");
  REQUIRE(r.has_value());
  CHECK_EQ(r->talker, std::string_view("GP"));
  CHECK(*r->time == (utc_time{12, 35, 19, 0, 0}));
  CHECK(r->status_valid);
  CHECK(r->fix_ok());
  CHECK_EQ(r->latitude->nanodegrees(), 48'117'300'000);
  CHECK_EQ(r->longitude->nanodegrees(), 11'516'666'667);
  CHECK(*r->speed_knots == (decimal{224, 1}));
  CHECK(*r->course_true == (decimal{844, 1}));
  CHECK(*r->date == (short_date{23, 3, 94}));
  CHECK(*r->magnetic_variation == (decimal{-31, 1}));
  CHECK(!r->mode.has_value());
  CHECK(!r->nav_status.has_value());
}

TEST_CASE("RMC: the LC99T's example with mode and navigational status [PS 2.2.1]") {
  const auto r = DECODE(
      rmc, "$GNRMC,032753.000,A,3149.333250,N,11706.946888,E,0.028,0.00,200422,,,D,C*2F\r\n");
  REQUIRE(r.has_value());
  CHECK_EQ(r->talker, std::string_view("GN"));
  CHECK_EQ(r->time->fraction_digits, 3);
  CHECK(*r->date == (short_date{20, 4, 22}));
  CHECK(!r->magnetic_variation.has_value());
  CHECK_EQ(*r->mode, 'D');
  CHECK_EQ(*r->nav_status, 'C');
  CHECK(r->fix_ok());
}

TEST_CASE("RMC: no fix, every optional field empty") {
  const auto r = DECODE(rmc, "$GPRMC,,V,,,,,,,,,,N*53\r\n");
  REQUIRE(r.has_value());
  CHECK(!r->time.has_value());
  CHECK(!r->status_valid);
  CHECK(!r->fix_ok());
  CHECK(!r->latitude.has_value());
  CHECK(!r->date.has_value());
  CHECK_EQ(*r->mode, 'N');
}

TEST_CASE("RMC: status A with mode N, E or S is not a fix to take time from") {
  const auto e =
      DECODE(rmc, "$GPRMC,000000.000,A,9000.000,S,18000.000,W,0.0,0.0,290224,,,E*6A\r\n");
  REQUIRE(e.has_value());
  CHECK(e->status_valid);
  CHECK(!e->fix_ok());
  const auto a =
      DECODE(rmc, "$GPRMC,000000.000,A,9000.000,S,18000.000,W,0.0,0.0,290224,,,A*6E\r\n");
  REQUIRE(a.has_value());
  CHECK(a->fix_ok());
  CHECK_EQ(a->latitude->nanodegrees(), -90'000'000'000);
  CHECK_EQ(a->longitude->nanodegrees(), -180'000'000'000);
}

TEST_CASE("RMC: malformed sentences are rejected with the field at fault") {
  // Ten fields (NMEA 2.0 has eleven).
  CHECK(fails(DECODE(rmc, "$GPRMC,,V,,,,,,,,*1D\r\n"), errc::too_few_fields, 10));
  // Status empty or not A/V.
  CHECK(fails(DECODE(rmc, "$GPRMC,,,,,,,,,,,*67\r\n"), errc::bad_value, 1));
  CHECK(fails(DECODE(rmc, "$GPRMC,,X,,,,,,,,,*3F\r\n"), errc::bad_value, 1));
  // Magnetic variation without its direction, and a direction without a value.
  CHECK(fails(DECODE(rmc, "$GPRMC,,V,,,,,,,,3.1,*1D\r\n"), errc::bad_value, 9));
  CHECK(fails(DECODE(rmc, "$GPRMC,,V,,,,,,,,,W*66\r\n"), errc::bad_value, 9));
  // A latitude with no hemisphere; a bad date; negative speed; an unknown mode.
  CHECK(fails(DECODE(rmc, "$GPRMC,,V,4807.038,,,,,,,,*2F\r\n"), errc::bad_value, 2));
  CHECK(fails(DECODE(rmc, "$GPRMC,,V,,,,,,,310494,,*3A\r\n"), errc::out_of_range, 8));
  CHECK(fails(DECODE(rmc, "$GPRMC,,V,,,,,-1.0,,,,*33\r\n"), errc::out_of_range, 6));
  CHECK(fails(DECODE(rmc, "$GPRMC,,V,,,,,,,,,,X*45\r\n"), errc::bad_value, 11));
  // A time that is not one.
  CHECK(fails(DECODE(rmc, "$GPRMC,250000,V,,,,,,,,,*36\r\n"), errc::out_of_range, 0));
}

TEST_CASE("decoders: another sentence type or a proprietary one is wrong_sentence") {
  CHECK(fails(DECODE(rmc, "$GPGSV,4,4,13*7B\r\n"), errc::wrong_sentence,
              decode_error::address_field));
  CHECK(
      fails(DECODE(gga, "$PSTMSAVEPAR*58\r\n"), errc::wrong_sentence, decode_error::address_field));
  CHECK(fails(DECODE(zda, "$GPRMC,,V,,,,,,,,,,N*53\r\n"), errc::wrong_sentence,
              decode_error::address_field));
  CHECK(fails(DECODE(gsa, "$GPRMC,,V,,,,,,,,,,N*53\r\n"), errc::wrong_sentence,
              decode_error::address_field));
  CHECK(fails(DECODE(gsv, "$GPRMC,,V,,,,,,,,,,N*53\r\n"), errc::wrong_sentence,
              decode_error::address_field));
  CHECK(fails(DECODE(gns, "$GPRMC,,V,,,,,,,,,,N*53\r\n"), errc::wrong_sentence,
              decode_error::address_field));
  CHECK(fails(DECODE(gbs, "$GPRMC,,V,,,,,,,,,,N*53\r\n"), errc::wrong_sentence,
              decode_error::address_field));
}

TEST_CASE("GGA: the reference example [DP] and the LC99T's [PS 2.2.2]") {
  const auto g =
      DECODE(gga, "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\r\n");
  REQUIRE(g.has_value());
  CHECK_EQ(g->quality, 1);
  CHECK_EQ(*g->satellites, 8);
  CHECK(*g->hdop == (decimal{9, 1}));
  CHECK(*g->altitude_m == (decimal{5454, 1}));
  CHECK(*g->geoid_separation_m == (decimal{469, 1}));
  CHECK(!g->dgps_age_s.has_value());
  CHECK(!g->dgps_station.has_value());

  const auto q =
      DECODE(gga, "$GNGGA,034221.000,3149.332992,N,11706.946415,E,2,25,0.6,49.3,M,-0.3,M,,*63\r\n");
  REQUIRE(q.has_value());
  CHECK_EQ(q->quality, 2);
  CHECK_EQ(*q->satellites, 25); // above the 12 older versions allowed
  CHECK(*q->geoid_separation_m == (decimal{-3, 1}));
}

TEST_CASE("GGA: a leap second with a fractional time [constructed]") {
  const auto g =
      DECODE(gga, "$GPGGA,235960.5,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*5A\r\n");
  REQUIRE(g.has_value());
  CHECK_EQ(g->time->second, 60);
  CHECK_EQ(g->time->nanoseconds(), 500'000'000u);
}

TEST_CASE("GGA: malformed sentences are rejected") {
  CHECK(fails(DECODE(gga, "$GPGGA,,,,,,0,,,,,,,*4A\r\n"), errc::too_few_fields, 13));
  CHECK(fails(DECODE(gga, "$GPGGA,,,,,,9,,,,,,,,*6F\r\n"), errc::out_of_range, 5));
  CHECK(fails(DECODE(gga, "$GPGGA,,,,,,,,,,,,,,*56\r\n"), errc::bad_value, 5)); // quality empty
  CHECK(fails(DECODE(gga, "$GPGGA,,,,,,0,,,545.4,F,,,,*0E\r\n"), errc::bad_value, 9));
  CHECK(fails(DECODE(gga, "$GPGGA,,,,,,0,,,,,,,,1024*61\r\n"), errc::out_of_range, 13));
  CHECK(fails(DECODE(gga, "$GPGGA,,,,,,0,,-0.9,,,,,,*6C\r\n"), errc::out_of_range, 7));
}

TEST_CASE("ZDA: the LC99T's example [PS 2.2.7] and one with a zone [NV]") {
  const auto z = DECODE(zda, "$GNZDA,051634.000,20,04,2022,,*49\r\n");
  REQUIRE(z.has_value());
  CHECK(*z->date == (civil_date{2022, 4, 20}));
  CHECK(*z->time == (utc_time{5, 16, 34, 3, 0}));
  CHECK(!z->zone_hours.has_value());
  const auto n = DECODE(zda, "$GPZDA,201530.00,04,07,2002,00,00*60\r\n");
  REQUIRE(n.has_value());
  CHECK(*n->date == (civil_date{2002, 7, 4}));
  CHECK_EQ(*n->zone_hours, 0);
  CHECK_EQ(*n->zone_minutes, 0);
}

TEST_CASE("ZDA: a negative zone and an empty date [constructed]") {
  const auto z = DECODE(zda, "$GPZDA,160012.71,11,03,2004,-1,00*7D\r\n");
  REQUIRE(z.has_value());
  CHECK_EQ(*z->zone_hours, -1);
  CHECK_EQ(z->time->nanoseconds(), 710'000'000u);
  const auto e = DECODE(zda, "$GPZDA,,,,,,*48\r\n");
  REQUIRE(e.has_value());
  CHECK(!e->date.has_value());
  CHECK(!e->time.has_value());
}

TEST_CASE("ZDA: partial or impossible dates and bad zones are rejected") {
  CHECK(fails(DECODE(zda, "$GPZDA,,20,04,,,*4E\r\n"), errc::bad_value, 1));
  CHECK(fails(DECODE(zda, "$GPZDA,,30,02,2024,,*4D\r\n"), errc::out_of_range, 1));
  CHECK(fails(DECODE(zda, "$GPZDA,,29,02,2100,,*42\r\n"), errc::out_of_range, 1));
  CHECK(DECODE(zda, "$GPZDA,,29,02,2000,,*43\r\n").has_value());
  CHECK(fails(DECODE(zda, "$GPZDA,,01,01,24,,*4E\r\n"), errc::bad_value, 3));
  CHECK(fails(DECODE(zda, "$GPZDA,,00,01,2024,,*4D\r\n"), errc::out_of_range, 1));
  CHECK(fails(DECODE(zda, "$GPZDA,,01,13,2024,,*4F\r\n"), errc::out_of_range, 2));
  CHECK(fails(DECODE(zda, "$GPZDA,,,,,14,*4D\r\n"), errc::out_of_range, 4));
  CHECK(fails(DECODE(zda, "$GPZDA,,,,,,60*4E\r\n"), errc::out_of_range, 5));
  CHECK(fails(DECODE(zda, "$GPZDA,,,,,*64\r\n"), errc::too_few_fields, 5));
}

TEST_CASE("GSA: the reference example [DP] and the LC99T's with system IDs [PS 2.2.4]") {
  const auto g = DECODE(gsa, "$GPGSA,A,3,04,05,,09,12,,,24,,,,,2.5,1.3,2.1*39\r\n");
  REQUIRE(g.has_value());
  CHECK_EQ(g->selection, 'A');
  CHECK_EQ(g->fix, 3);
  CHECK_EQ(g->used, 5);
  CHECK_EQ(g->ids[0], 4);
  CHECK_EQ(g->ids[2], 9);
  CHECK_EQ(g->ids[4], 24);
  CHECK(*g->pdop == (decimal{25, 1}));
  CHECK(*g->vdop == (decimal{21, 1}));
  CHECK(!g->system_id.has_value());

  const auto q = DECODE(gsa, "$GNGSA,A,3,90,91,82,,,,,,,,,,1.2,0.7,1.0,2*3C\r\n");
  REQUIRE(q.has_value());
  CHECK_EQ(q->used, 3);
  CHECK_EQ(*q->system_id, 2);
}

TEST_CASE("GSA: twelve satellites fit; a bad fix mode is rejected") {
  const auto g = DECODE(gsa, "$GPGSA,M,2,01,02,03,04,05,06,07,08,09,10,11,12,1.0,1.0,1.0*3D\r\n");
  REQUIRE(g.has_value());
  CHECK_EQ(g->used, 12);
  CHECK_EQ(g->ids[11], 12);
  CHECK(fails(DECODE(gsa, "$GPGSA,A,0,,,,,,,,,,,,,,,*1F\r\n"), errc::out_of_range, 1));
  CHECK(fails(DECODE(gsa, "$GPGSA,A,4,,,,,,,,,,,,,,,*1B\r\n"), errc::out_of_range, 1));
  CHECK(fails(DECODE(gsa, "$GPGSA,X,3,,,,,,,,,,,,,,,*05\r\n"), errc::bad_value, 0));
  CHECK(fails(DECODE(gsa, "$GPGSA,A,3,,,,,,,,,,,,,,*30\r\n"), errc::too_few_fields, 16));
  CHECK(fails(DECODE(gsa, "$GPGSA,A,3,,,,,,,,,,,,,,,,G*77\r\n"), errc::bad_value, 17));
}

TEST_CASE("GSV: the reference example [DP], with four satellites") {
  const auto g =
      DECODE(gsv, "$GPGSV,2,1,08,01,40,083,46,02,17,308,41,12,07,344,39,14,22,228,45*75\r\n");
  REQUIRE(g.has_value());
  CHECK_EQ(g->total_messages, 2);
  CHECK_EQ(g->message_number, 1);
  CHECK_EQ(g->satellites_in_view, 8);
  CHECK_EQ(g->count, 4);
  CHECK(g->satellites[0] == (gsv_satellite{1, 40, 83, 46}));
  CHECK(g->satellites[3] == (gsv_satellite{14, 22, 228, 45}));
  CHECK(!g->signal_id.has_value());
}

TEST_CASE("GSV: the LC99T's pair with signal IDs and an all-empty padding entry [PS 2.2.3]") {
  const auto a =
      DECODE(gsv, "$GPGSV,2,1,07,14,81,191,42,17,55,339,41,03,47,081,38,19,37,308,37,1*68\r\n");
  REQUIRE(a.has_value());
  CHECK_EQ(a->count, 4);
  CHECK_EQ(*a->signal_id, 1);
  const auto b = DECODE(gsv, "$GPGSV,2,2,07,06,35,246,37,01,29,041,37,30,16,205,,,,,,1*5F\r\n");
  REQUIRE(b.has_value());
  CHECK_EQ(b->count, 3);
  CHECK(b->satellites[2] == (gsv_satellite{30, 16, 205, std::nullopt}));
  CHECK_EQ(*b->signal_id, 1);
}

TEST_CASE("GSV: no satellite entries, a negative elevation, an untracked satellite") {
  const auto e = DECODE(gsv, "$GPGSV,4,4,13*7B\r\n");
  REQUIRE(e.has_value());
  CHECK_EQ(e->count, 0);
  const auto n = DECODE(gsv, "$GPGSV,1,1,04,01,-05,083,,02,17,308,41,,,,,14,22,228,45*69\r\n");
  REQUIRE(n.has_value());
  CHECK_EQ(n->count, 3);
  CHECK_EQ(*n->satellites[0].elevation_deg, -5);
  CHECK(!n->satellites[0].snr_dbhz.has_value());
  CHECK_EQ(n->satellites[2].id, 14);
}

TEST_CASE("GSV: malformed sentences are rejected") {
  // Two fields left over after the header: neither an entry nor a signal ID.
  CHECK(fails(DECODE(gsv, "$GPGSV,1,1,01,01,40*7D\r\n"), errc::bad_value, 4));
  CHECK(fails(DECODE(gsv, "$GPGSV,1,2,01*7B\r\n"), errc::out_of_range, 1));
  CHECK(fails(DECODE(gsv, "$GPGSV,0,0,01*78\r\n"), errc::out_of_range, 1));
  CHECK(fails(DECODE(gsv, "$GPGSV,1,1,01,,40,083,46*45\r\n"), errc::bad_value, 3));
  CHECK(fails(DECODE(gsv, "$GPGSV,1,1,01,01,91,083,46*48\r\n"), errc::out_of_range, 4));
  CHECK(fails(DECODE(gsv, "$GPGSV,1,1,01,01,40,360,46*4A\r\n"), errc::out_of_range, 5));
  CHECK(fails(DECODE(gsv, "$GPGSV,1,1,01,01,40,083,100*77\r\n"), errc::out_of_range, 6));
  CHECK(fails(DECODE(gsv, "$GPGSV,1,1,01,01,40,083,29.0*53\r\n"), errc::bad_value, 6));
  CHECK(fails(DECODE(gsv, "$GPGSV,1,1*55\r\n"), errc::too_few_fields, 2));
}

TEST_CASE("GNS: NovAtel's example [NV] and one with three systems and a status [constructed]") {
  const auto g =
      DECODE(gns, "$GNGNS,014035.00,4332.69262,S,17235.48549,E,RR,13,0.9,25.63,11.24,,*70\r\n");
  REQUIRE(g.has_value());
  CHECK_EQ(g->modes, std::string_view("RR"));
  CHECK_EQ(*g->satellites, 13);
  CHECK(g->latitude->negative);
  CHECK(*g->altitude_m == (decimal{2563, 2}));
  CHECK(!g->nav_status.has_value());
  const auto h =
      DECODE(gns, "$GNGNS,123519.00,4807.038,N,01131.000,E,AAN,08,0.9,545.4,46.9,,,S*6C\r\n");
  REQUIRE(h.has_value());
  CHECK_EQ(h->modes, std::string_view("AAN"));
  CHECK_EQ(*h->nav_status, 'S');
}

TEST_CASE("GNS: an empty or unknown mode is rejected") {
  CHECK(fails(DECODE(gns, "$GNGNS,,,,,,,,,,,,*53\r\n"), errc::bad_value, 5));
  CHECK(fails(DECODE(gns, "$GNGNS,,,,,,AX,,,,,,*4A\r\n"), errc::bad_value, 5));
  CHECK(fails(DECODE(gns, "$GNGNS,,,,,,N,,,,,*31\r\n"), errc::too_few_fields, 11));
}

TEST_CASE("GBS: negative error values [MM] and NMEA 4.10 IDs [constructed]") {
  const auto g = DECODE(gbs, "$GPGBS,015509.00,-0.031,-0.186,0.219,19,0.000,-0.354,6.972*4D\r\n");
  REQUIRE(g.has_value());
  CHECK(*g->error_lat_m == (decimal{-31, 3}));
  CHECK_EQ(*g->failed_id, 19);
  CHECK(*g->bias_m == (decimal{-354, 3}));
  CHECK(!g->system_id.has_value());
  const auto h = DECODE(gbs, "$GNGBS,123519.00,1.2,0.8,2.1,,,,,1,1*5A\r\n");
  REQUIRE(h.has_value());
  CHECK(!h->failed_id.has_value());
  CHECK_EQ(*h->system_id, 1);
  CHECK_EQ(*h->signal_id, 1);
  CHECK(fails(DECODE(gbs, "$GPGBS,,,,,,,*6D\r\n"), errc::too_few_fields, 7));
}

TEST_CASE("decoders: fields past the last known one are ignored") {
  const auto r = DECODE(rmc, "$GPRMC,,V,,,,,,,,,,N,V,extra*7F\r\n");
  REQUIRE(r.has_value());
  CHECK_EQ(*r->nav_status, 'V');
}
