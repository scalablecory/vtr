// Decoders for the standard sentences a timing receiver needs: time and date (RMC, ZDA),
// fix validity and quality (RMC, GGA, GNS, GSA), satellites used and in view (GGA, GSA,
// GSV), dilution of precision (GSA, GGA), position (RMC, GGA, GNS) and RAIM error
// estimates (GBS). Each takes any talker ("GP", "GN", "GL", "GA", "GB", "BD", "GQ").
// String views in the results point into the sentence's storage.
//
// Field layouts are those of NMEA 0183 4.11; fields added by later versions (RMC's mode
// in 2.3 and navigational status in 4.10, GSA's and GSV's system and signal IDs in 4.10)
// are optional, and fields beyond the last one known are ignored.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include <vtr/nmea/fields.hpp>

namespace vtr::nmea {

// FAA mode indicator (RMC, GNS per system): A autonomous, D differential, E estimated
// (dead reckoning), F float RTK, M manual input, N not valid, P precise, R RTK, S
// simulator.
inline constexpr std::string_view mode_chars = "ADEFMNPRS";
// Navigational status (RMC, GNS, NMEA 4.10): S safe, C caution, U unsafe, V not valid.
inline constexpr std::string_view nav_status_chars = "SCUV";

struct rmc {
  std::string_view talker;
  std::optional<utc_time> time;
  bool status_valid = false; // 'A'; 'V' is a warning (no valid fix)
  std::optional<coordinate> latitude;
  std::optional<coordinate> longitude;
  std::optional<decimal> speed_knots;
  std::optional<decimal> course_true;
  std::optional<short_date> date;
  std::optional<decimal> magnetic_variation; // west negative
  std::optional<char> mode;                  // NMEA 2.3 and later
  std::optional<char> nav_status;            // NMEA 4.10 and later

  // A fix to take time from: status A and, when sent, a mode other than N (not valid),
  // E (estimated) or S (simulator).
  constexpr bool fix_ok() const noexcept {
    return status_valid && (!mode || (*mode != 'N' && *mode != 'E' && *mode != 'S'));
  }
};

struct gga {
  std::string_view talker;
  std::optional<utc_time> time;
  std::optional<coordinate> latitude;
  std::optional<coordinate> longitude;
  std::uint8_t quality = 0; // 0 invalid, 1 GPS, 2 DGPS, 3 PPS, 4 RTK, 5 float RTK,
                            // 6 estimated, 7 manual, 8 simulator
  std::optional<std::uint8_t> satellites;
  std::optional<decimal> hdop;
  std::optional<decimal> altitude_m; // above mean sea level
  std::optional<decimal> geoid_separation_m;
  std::optional<decimal> dgps_age_s;
  std::optional<std::uint16_t> dgps_station; // 0 to 1023
};

struct zda {
  std::string_view talker;
  std::optional<utc_time> time;
  std::optional<civil_date> date;           // day, month and year all present, or none
  std::optional<std::int8_t> zone_hours;    // -13 to 13
  std::optional<std::uint8_t> zone_minutes; // 0 to 59
};

struct gsa {
  static constexpr std::size_t slots = 12;
  std::string_view talker;
  char selection = 'A';                   // 'M' manual 2D/3D, 'A' automatic
  std::uint8_t fix = 1;                   // 1 no fix, 2 2D, 3 3D
  std::array<std::uint16_t, slots> ids{}; // satellites used, empty slots skipped
  std::uint8_t used = 0;                  // entries of `ids` filled
  std::optional<decimal> pdop;
  std::optional<decimal> hdop;
  std::optional<decimal> vdop;
  std::optional<std::uint8_t> system_id; // NMEA 4.10: 1 GPS, 2 GLONASS, 3 Galileo, 4 BeiDou,
                                         // 5 QZSS, 6 NavIC
};

struct gsv_satellite {
  std::uint16_t id = 0;
  std::optional<std::int8_t> elevation_deg; // -90 to 90
  std::optional<std::uint16_t> azimuth_deg; // 0 to 359
  std::optional<std::uint8_t> snr_dbhz;     // 0 to 99; absent when not tracked
  friend constexpr bool operator==(const gsv_satellite&, const gsv_satellite&) = default;
};

struct gsv {
  std::string_view talker;
  std::uint8_t total_messages = 1; // 1 to 9
  std::uint8_t message_number = 1; // 1 to total_messages
  std::uint16_t satellites_in_view = 0;
  std::array<gsv_satellite, 4> satellites{};
  std::uint8_t count = 0;                // entries of `satellites` filled
  std::optional<std::uint8_t> signal_id; // NMEA 4.10
};

struct gns {
  std::string_view talker;
  std::optional<utc_time> time;
  std::optional<coordinate> latitude;
  std::optional<coordinate> longitude;
  std::string_view modes; // one mode character per system (GPS, GLONASS, Galileo, ...)
  std::optional<std::uint8_t> satellites;
  std::optional<decimal> hdop;
  std::optional<decimal> altitude_m;
  std::optional<decimal> geoid_separation_m;
  std::optional<decimal> dgps_age_s;
  std::optional<std::uint16_t> dgps_station;
  std::optional<char> nav_status; // NMEA 4.10
};

struct gbs {
  std::string_view talker;
  std::optional<utc_time> time;
  std::optional<decimal> error_lat_m;
  std::optional<decimal> error_lon_m;
  std::optional<decimal> error_alt_m;
  std::optional<std::uint16_t> failed_id; // most likely failed satellite
  std::optional<decimal> probability;     // of missed detection
  std::optional<decimal> bias_m;          // of the failed satellite
  std::optional<decimal> bias_stddev_m;
  std::optional<std::uint8_t> system_id; // NMEA 4.10
  std::optional<std::uint8_t> signal_id; // NMEA 4.10
};

namespace detail {
template <class T>
constexpr decoded<T> finish(const field_reader& r, T&& v) noexcept {
  return r.result(static_cast<T&&>(v));
}

constexpr bool is_type(const parsed& p, std::string_view type, field_reader& r) noexcept {
  if (p.proprietary || p.type != type) {
    r.fail_address(errc::wrong_sentence);
    return false;
  }
  return true;
}

constexpr std::optional<coordinate> coord(field_reader& r, bool longitude) noexcept {
  const std::string_view v = r.raw();
  const std::string_view h = r.raw();
  auto c = parse_coordinate(v, h, longitude);
  if (!c) {
    r.fail_at(c.error(), r.index() - 2);
    return std::nullopt;
  }
  return *c;
}

template <class T>
constexpr std::optional<T> narrow(std::optional<std::uint32_t> v) noexcept {
  if (!v)
    return std::nullopt;
  return static_cast<T>(*v);
}

constexpr std::optional<decimal> nonnegative(field_reader& r, std::optional<decimal> d) noexcept {
  if (d && d->units < 0)
    r.fail(errc::out_of_range);
  return d;
}
} // namespace detail

// $--RMC,hhmmss.ss,A,llll.ll,a,yyyyy.yy,a,x.x,x.x,ddmmyy,x.x,a[,m[,s]]*hh
constexpr decoded<rmc> decode_rmc(const parsed& p) noexcept {
  field_reader r(p.fields);
  rmc out;
  out.talker = p.talker;
  if (detail::is_type(p, "RMC", r) && require_fields(p, 11, r)) {
    out.time = r.next(parse_time);
    out.status_valid = r.need(r.next(parse_char, std::string_view("AV"))) == 'A';
    out.latitude = detail::coord(r, false);
    out.longitude = detail::coord(r, true);
    out.speed_knots = detail::nonnegative(r, r.next(parse_decimal));
    out.course_true = detail::nonnegative(r, r.next(parse_decimal));
    out.date = r.next(parse_short_date);
    const auto var = detail::nonnegative(r, r.next(parse_decimal));
    const auto dir = r.next(parse_char, std::string_view("EW"));
    if (var.has_value() != dir.has_value())
      r.fail_at(errc::bad_value, r.index() - 2); // the variation's field
    else if (var)
      out.magnetic_variation = decimal{*dir == 'W' ? -var->units : var->units, var->scale};
    if (r.has_more())
      out.mode = r.next(parse_char, mode_chars);
    if (r.has_more())
      out.nav_status = r.next(parse_char, nav_status_chars);
  }
  return detail::finish(r, static_cast<rmc&&>(out));
}

// $--GGA,hhmmss.ss,llll.ll,a,yyyyy.yy,a,x,xx,x.x,x.x,M,x.x,M,x.x,xxxx*hh
constexpr decoded<gga> decode_gga(const parsed& p) noexcept {
  field_reader r(p.fields);
  gga out;
  out.talker = p.talker;
  if (detail::is_type(p, "GGA", r) && require_fields(p, 14, r)) {
    out.time = r.next(parse_time);
    out.latitude = detail::coord(r, false);
    out.longitude = detail::coord(r, true);
    out.quality = static_cast<std::uint8_t>(r.need(r.next(parse_uint, 8u)));
    out.satellites = detail::narrow<std::uint8_t>(r.next(parse_uint, 255u));
    out.hdop = detail::nonnegative(r, r.next(parse_decimal));
    out.altitude_m = r.next(parse_decimal);
    r.unit('M');
    out.geoid_separation_m = r.next(parse_decimal);
    r.unit('M');
    out.dgps_age_s = detail::nonnegative(r, r.next(parse_decimal));
    out.dgps_station = detail::narrow<std::uint16_t>(r.next(parse_uint, 1023u));
  }
  return detail::finish(r, static_cast<gga&&>(out));
}

// $--ZDA,hhmmss.ss,xx,xx,xxxx,xx,xx*hh
constexpr decoded<zda> decode_zda(const parsed& p) noexcept {
  field_reader r(p.fields);
  zda out;
  out.talker = p.talker;
  if (detail::is_type(p, "ZDA", r) && require_fields(p, 6, r)) {
    out.time = r.next(parse_time);
    const auto day = r.next(parse_uint, 31u);
    const auto month = r.next(parse_uint, 12u);
    const std::string_view year_text = r.raw();
    if (!year_text.empty() && year_text.size() != 4)
      r.fail(errc::bad_value);
    const auto year = parse_uint(year_text, 9999u);
    if (!year)
      r.fail(year.error());
    if (r.ok()) {
      const bool any = day || month || *year;
      if (any && !(day && month && *year))
        r.fail_at(errc::bad_value, 1);
      else if (any) {
        if (*month < 1 || *day < 1 || *day > days_in_month(**year, *month))
          r.fail_at(errc::out_of_range, 1);
        else
          out.date = civil_date{static_cast<std::uint16_t>(**year),
                                static_cast<std::uint8_t>(*month), static_cast<std::uint8_t>(*day)};
      }
    }
    const auto zh = r.next(parse_int, -13, 13);
    if (zh)
      out.zone_hours = static_cast<std::int8_t>(*zh);
    out.zone_minutes = detail::narrow<std::uint8_t>(r.next(parse_uint, 59u));
  }
  return detail::finish(r, static_cast<zda&&>(out));
}

// $--GSA,a,x,xx,xx,xx,xx,xx,xx,xx,xx,xx,xx,xx,xx,x.x,x.x,x.x[,h]*hh
constexpr decoded<gsa> decode_gsa(const parsed& p) noexcept {
  field_reader r(p.fields);
  gsa out;
  out.talker = p.talker;
  if (detail::is_type(p, "GSA", r) && require_fields(p, 17, r)) {
    out.selection = r.need(r.next(parse_char, std::string_view("MA")));
    out.fix = static_cast<std::uint8_t>(r.need(r.next(parse_uint, 3u)));
    if (r.ok() && out.fix < 1)
      r.fail(errc::out_of_range);
    for (std::size_t i = 0; i < gsa::slots; ++i) {
      const auto id = r.next(parse_uint, 999u);
      if (id)
        out.ids[out.used++] = static_cast<std::uint16_t>(*id);
    }
    out.pdop = detail::nonnegative(r, r.next(parse_decimal));
    out.hdop = detail::nonnegative(r, r.next(parse_decimal));
    out.vdop = detail::nonnegative(r, r.next(parse_decimal));
    if (r.has_more())
      out.system_id = r.next(parse_hex_digit);
  }
  return detail::finish(r, static_cast<gsa&&>(out));
}

// $--GSV,x,x,xx,(xx,xx,xxx,xx){0..4}[,h]*hh
constexpr decoded<gsv> decode_gsv(const parsed& p) noexcept {
  field_reader r(p.fields);
  gsv out;
  out.talker = p.talker;
  const std::size_t n = p.fields.size();
  if (detail::is_type(p, "GSV", r) && require_fields(p, 3, r)) {
    // Four fields per satellite, then the NMEA 4.10 signal ID if one is left over.
    const std::size_t rest = n - 3;
    if (rest % 4 > 1 || rest > 17) {
      r.fail_at(errc::bad_value, n - 1);
      return std::unexpected(*r.error());
    }
    out.total_messages = static_cast<std::uint8_t>(r.need(r.next(parse_uint, 9u)));
    out.message_number = static_cast<std::uint8_t>(r.need(r.next(parse_uint, 9u)));
    if (r.ok() && (out.total_messages < 1 || out.message_number < 1 ||
                   out.message_number > out.total_messages))
      r.fail(errc::out_of_range);
    out.satellites_in_view = static_cast<std::uint16_t>(r.need(r.next(parse_uint, 999u)));
    for (std::size_t i = 0; i < rest / 4; ++i) {
      const std::size_t first = r.index();
      const auto id = r.next(parse_uint, 999u);
      const auto el = r.next(parse_int, -90, 90);
      const auto az = r.next(parse_uint, 359u);
      const auto snr = r.next(parse_uint, 99u);
      if (!id) {
        // Padding: an all-empty entry is skipped; data without an ID is an error.
        if (el || az || snr)
          r.fail_at(errc::bad_value, first);
        continue;
      }
      gsv_satellite& s = out.satellites[out.count++];
      s.id = static_cast<std::uint16_t>(*id);
      if (el)
        s.elevation_deg = static_cast<std::int8_t>(*el);
      s.azimuth_deg = detail::narrow<std::uint16_t>(az);
      s.snr_dbhz = detail::narrow<std::uint8_t>(snr);
    }
    if (rest % 4 == 1)
      out.signal_id = r.next(parse_hex_digit);
  }
  return detail::finish(r, static_cast<gsv&&>(out));
}

// $--GNS,hhmmss.ss,llll.ll,a,yyyyy.yy,a,c--c,xx,x.x,x.x,x.x,x.x,x.x[,a]*hh
constexpr decoded<gns> decode_gns(const parsed& p) noexcept {
  field_reader r(p.fields);
  gns out;
  out.talker = p.talker;
  if (detail::is_type(p, "GNS", r) && require_fields(p, 12, r)) {
    out.time = r.next(parse_time);
    out.latitude = detail::coord(r, false);
    out.longitude = detail::coord(r, true);
    out.modes = r.raw();
    if (out.modes.empty())
      r.fail(errc::bad_value);
    for (char c : out.modes)
      if (mode_chars.find(c) == std::string_view::npos)
        r.fail(errc::bad_value);
    out.satellites = detail::narrow<std::uint8_t>(r.next(parse_uint, 255u));
    out.hdop = detail::nonnegative(r, r.next(parse_decimal));
    out.altitude_m = r.next(parse_decimal);
    out.geoid_separation_m = r.next(parse_decimal);
    out.dgps_age_s = detail::nonnegative(r, r.next(parse_decimal));
    out.dgps_station = detail::narrow<std::uint16_t>(r.next(parse_uint, 1023u));
    if (r.has_more())
      out.nav_status = r.next(parse_char, nav_status_chars);
  }
  return detail::finish(r, static_cast<gns&&>(out));
}

// $--GBS,hhmmss.ss,x.x,x.x,x.x,xx,x.x,x.x,x.x[,h,h]*hh
constexpr decoded<gbs> decode_gbs(const parsed& p) noexcept {
  field_reader r(p.fields);
  gbs out;
  out.talker = p.talker;
  if (detail::is_type(p, "GBS", r) && require_fields(p, 8, r)) {
    out.time = r.next(parse_time);
    out.error_lat_m = r.next(parse_decimal);
    out.error_lon_m = r.next(parse_decimal);
    out.error_alt_m = r.next(parse_decimal);
    out.failed_id = detail::narrow<std::uint16_t>(r.next(parse_uint, 999u));
    out.probability = r.next(parse_decimal);
    out.bias_m = r.next(parse_decimal);
    out.bias_stddev_m = r.next(parse_decimal);
    if (r.has_more())
      out.system_id = r.next(parse_hex_digit);
    if (r.has_more())
      out.signal_id = r.next(parse_hex_digit);
  }
  return detail::finish(r, static_cast<gbs&&>(out));
}

} // namespace vtr::nmea
