// Decoders for four more standard sentences: course and speed (VTG), position without its
// quality (GLL), how large the receiver thinks its errors are (GST), and what it has to say
// in words (TXT). As those of sentences.hpp: any talker, exact values, views into the
// sentence's storage.
//
// Field layouts are those of NMEA 0183 4.11. The mode at the end of VTG and GLL came with
// 2.3 and is optional.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include <vtr/nmea/fields.hpp>
#include <vtr/nmea/sentences.hpp>

namespace vtr::nmea {

// Course and speed over the ground.
struct vtg {
  std::string_view talker;
  std::optional<decimal> course_true; // degrees; often empty when the receiver stands still
  std::optional<decimal> course_magnetic;
  std::optional<decimal> speed_knots;
  std::optional<decimal> speed_kmh;
  std::optional<char> mode; // one of mode_chars
};

// Position and its time of day.
struct gll {
  std::string_view talker;
  std::optional<coordinate> latitude;
  std::optional<coordinate> longitude;
  std::optional<utc_time> time;
  bool status_valid = false; // 'A'; 'V' is a warning (no valid fix)
  std::optional<char> mode;  // one of mode_chars

  // A position to go by, as rmc::fix_ok.
  constexpr bool fix_ok() const noexcept {
    return status_valid && (!mode || (*mode != 'N' && *mode != 'E' && *mode != 'S'));
  }
};

// The receiver's own estimate of its errors, one standard deviation each, in metres.
struct gst {
  std::string_view talker;
  std::optional<utc_time> time;
  std::optional<decimal> range_rms_m; // of the distances to the satellites
  std::optional<decimal> major_m;     // the error ellipse on the ground
  std::optional<decimal> minor_m;
  std::optional<decimal> orientation_deg; // of its longer axis, from north
  std::optional<decimal> latitude_m;
  std::optional<decimal> longitude_m;
  std::optional<decimal> altitude_m;
};

// A text from the receiver, such as "ANTSTATUS=OPEN". A long one comes in several.
struct txt {
  std::string_view talker;
  std::uint8_t total_messages = 1; // 1 to 99
  std::uint8_t message_number = 1; // 1 to total_messages
  std::uint8_t identifier = 0;     // the maker's: u-blox has 0 error, 1 warning, 2 notice
  std::string_view text;           // as sent, commas included
};

// $--VTG,x.x,T,x.x,M,x.x,N,x.x,K[,m]*hh
constexpr decoded<vtg> decode_vtg(const parsed& split) noexcept {
  field_reader r(split.fields);
  vtg out;
  out.talker = split.talker;
  if (detail::is_type(split, "VTG", r) && require_fields(split, 8, r)) {
    out.course_true = detail::nonnegative(r, r.next(parse_decimal));
    r.unit('T');
    out.course_magnetic = detail::nonnegative(r, r.next(parse_decimal));
    r.unit('M');
    out.speed_knots = detail::nonnegative(r, r.next(parse_decimal));
    r.unit('N');
    out.speed_kmh = detail::nonnegative(r, r.next(parse_decimal));
    r.unit('K');
    if (r.has_more())
      out.mode = r.next(parse_char, mode_chars);
  }
  return detail::finish(r, static_cast<vtg&&>(out));
}

// $--GLL,llll.ll,a,yyyyy.yy,a,hhmmss.ss,A[,m]*hh
constexpr decoded<gll> decode_gll(const parsed& split) noexcept {
  field_reader r(split.fields);
  gll out;
  out.talker = split.talker;
  if (detail::is_type(split, "GLL", r) && require_fields(split, 6, r)) {
    out.latitude = detail::coord(r, false);
    out.longitude = detail::coord(r, true);
    out.time = r.next(parse_time);
    out.status_valid = r.need(r.next(parse_char, std::string_view("AV"))) == 'A';
    if (r.has_more())
      out.mode = r.next(parse_char, mode_chars);
  }
  return detail::finish(r, static_cast<gll&&>(out));
}

// $--GST,hhmmss.ss,x.x,x.x,x.x,x.x,x.x,x.x,x.x*hh
constexpr decoded<gst> decode_gst(const parsed& split) noexcept {
  field_reader r(split.fields);
  gst out;
  out.talker = split.talker;
  if (detail::is_type(split, "GST", r) && require_fields(split, 8, r)) {
    out.time = r.next(parse_time);
    out.range_rms_m = detail::nonnegative(r, r.next(parse_decimal));
    out.major_m = detail::nonnegative(r, r.next(parse_decimal));
    out.minor_m = detail::nonnegative(r, r.next(parse_decimal));
    out.orientation_deg = detail::nonnegative(r, r.next(parse_decimal));
    out.latitude_m = detail::nonnegative(r, r.next(parse_decimal));
    out.longitude_m = detail::nonnegative(r, r.next(parse_decimal));
    out.altitude_m = detail::nonnegative(r, r.next(parse_decimal));
  }
  return detail::finish(r, static_cast<gst&&>(out));
}

// $--TXT,xx,xx,xx,c--c*hh
constexpr decoded<txt> decode_txt(const parsed& split) noexcept {
  field_reader r(split.fields);
  txt out;
  out.talker = split.talker;
  if (detail::is_type(split, "TXT", r) && require_fields(split, 4, r)) {
    out.total_messages = static_cast<std::uint8_t>(r.need(r.next(parse_uint, 99u)));
    out.message_number = static_cast<std::uint8_t>(r.need(r.next(parse_uint, 99u)));
    if (r.ok() && (out.total_messages < 1 || out.message_number < 1 ||
                   out.message_number > out.total_messages))
      r.fail(errc::out_of_range);
    out.identifier = static_cast<std::uint8_t>(r.need(r.next(parse_uint, 99u)));
    // The text is the rest: some receivers write commas in it.
    std::string_view rest = split.fields.text();
    for (int skipped = 0; skipped < 3; ++skipped)
      rest.remove_prefix(rest.find(',') + 1);
    out.text = rest;
  }
  return detail::finish(r, static_cast<txt&&>(out));
}

} // namespace vtr::nmea
