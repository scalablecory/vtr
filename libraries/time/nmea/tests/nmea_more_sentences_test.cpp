// VTG, GLL, GST and TXT, and decode<T>. The samples are Dale DePriest's (GLL) and Trimble's
// published ones (VTG); the others are constructed for one case each.
#include <string_view>

#include "helpers.hpp"
#include <vtr/nmea/decode.hpp>
#include <vtr/nmea/degrees.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::nmea;

namespace {
template <class T>
decoded<T> read(std::string_view text) {
  auto& kept = nmea_test::keep(text);
  if (!kept.framed)
    return std::unexpected(decode_error{errc::bad_address, 0xee});
  return decode<T>(kept.s);
}
bool fails(const auto& r, errc e, std::uint8_t field) {
  return !r.has_value() && r.error() == decode_error{e, field};
}
// Another program's own kind of sentence.
struct depth {
  std::optional<decimal> metres;
  static decoded<depth> from(const parsed& p) {
    field_reader r(p.fields);
    depth out;
    if (p.type != "DPT")
      r.fail_address(errc::wrong_sentence);
    else
      out.metres = r.next(parse_decimal);
    return r.result(out);
  }
};
} // namespace

TEST_CASE("VTG: course and speed in both units, with and without a mode") {
  const auto r = read<vtg>("$GPVTG,054.7,T,034.4,M,005.5,N,010.2,K*48\r\n");
  REQUIRE(r.has_value());
  CHECK_EQ(r->talker, std::string_view("GP"));
  CHECK(*r->course_true == (decimal{547, 1}));
  CHECK(*r->course_magnetic == (decimal{344, 1}));
  CHECK(*r->speed_knots == (decimal{55, 1}));
  CHECK(*r->speed_kmh == (decimal{102, 1}));
  CHECK(!r->mode.has_value());
  const auto still = read<vtg>("$GNVTG,270.4,T,,M,2.6,N,4.8,K,A*1A\r\n");
  REQUIRE(still.has_value());
  CHECK(!still->course_magnetic.has_value());
  CHECK_EQ(*still->mode, 'A');
}

TEST_CASE("VTG: a unit in the wrong place and a negative speed are errors") {
  CHECK(fails(read<vtg>("$GNVTG,1.0,M,,M,,N,,K*66\r\n"), errc::bad_value, 1));
  CHECK(fails(read<vtg>("$GNVTG,,T,,M,-1.0,N,,K*52\r\n"), errc::out_of_range, 4));
}

TEST_CASE("GLL: a position, its time and whether it counts") {
  const auto r = read<gll>("$GPGLL,4916.45,N,12311.12,W,225444,A*31\r\n");
  REQUIRE(r.has_value());
  CHECK_EQ(degrees(*r->latitude), 49.274166667);
  CHECK_EQ(degrees(*r->longitude), -123.185333333);
  CHECK(*r->time == (utc_time{22, 54, 44, 0, 0}));
  CHECK(r->fix_ok());
  CHECK(fails(read<gll>("$GNGLL,4916.45,N,12311.12,W,225444,X*36\r\n"), errc::bad_value, 5));
}

TEST_CASE("GST: the errors, and an empty ellipse") {
  const auto r = read<gst>("$GNGST,082356.00,1.8,,,,1.7,1.3,2.2*60\r\n");
  REQUIRE(r.has_value());
  CHECK(*r->range_rms_m == (decimal{18, 1}));
  CHECK(!r->major_m.has_value());
  CHECK(*r->latitude_m == (decimal{17, 1}));
  CHECK(*r->longitude_m == (decimal{13, 1}));
  CHECK(*r->altitude_m == (decimal{22, 1}));
  CHECK(fails(read<gst>("$GNGST,,,,,,-1.0,1.3,2.2*49\r\n"), errc::out_of_range, 5));
}

TEST_CASE("TXT: the text as sent, with its commas") {
  const auto r = read<txt>("$GNTXT,01,01,02,ANTSTATUS=OPEN, SHORT*6B\r\n");
  REQUIRE(r.has_value());
  CHECK_EQ(r->total_messages, 1);
  CHECK_EQ(r->identifier, 2);
  CHECK_EQ(r->text, std::string_view("ANTSTATUS=OPEN, SHORT"));
  CHECK(fails(read<txt>("$GNTXT,02,03,02,X*0A\r\n"), errc::out_of_range, 1));
  CHECK(fails(read<txt>("$GNTXT,1,1,2*4F\r\n"), errc::too_few_fields, 3));
}

TEST_CASE("decode<T>: another kind, no kind, and a program's own kind") {
  CHECK(fails(read<gga>("$GPGLL,4916.45,N,12311.12,W,225444,A*31\r\n"), errc::wrong_sentence,
              decode_error::address_field));
  CHECK(read<gll>("$GPGLL,4916.45,N,12311.12,W,225444,A*31\r\n").has_value());
  basic_framer<> framer;
  int seen = 0;
  framer.feed_all("$X,1*45\r\n$SDDPT,2.4,*7F\r\n", [&](const sentence& s) {
    const auto d = decode<depth>(s);
    if (s.body.starts_with("X"))
      CHECK(fails(d, errc::bad_address, decode_error::address_field));
    else
      CHECK(d && *d->metres == (decimal{24, 1}));
    ++seen;
  });
  CHECK_EQ(seen, 2);
}

TEST_CASE("decode<T>: each kind the library knows goes to its decoder") {
  constexpr decode_error another{errc::wrong_sentence, decode_error::address_field};
  auto& kept = nmea_test::keep("$SDDPT,2.4,*7F\r\n");
  REQUIRE(kept.framed);
  const auto refuses = [&]<class... T>(std::type_identity<T>...) {
    return ((decode<T>(kept.s).error() == another) && ...);
  };
  CHECK(refuses(std::type_identity<rmc>{}, std::type_identity<gga>{}, std::type_identity<zda>{},
                std::type_identity<gsa>{}, std::type_identity<gsv>{}, std::type_identity<gns>{},
                std::type_identity<gbs>{}, std::type_identity<vtg>{}, std::type_identity<gll>{},
                std::type_identity<gst>{}, std::type_identity<txt>{},
                std::type_identity<pstm_ppsdata>{}, std::type_identity<pstm_utc>{},
                std::type_identity<pstm_poshold>{}, std::type_identity<pstm_pps_reply>{}));
}
