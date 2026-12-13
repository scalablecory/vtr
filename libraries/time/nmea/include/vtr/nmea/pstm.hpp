// ST Teseo proprietary sentences ($PSTM...) as the Quectel LC29T(AA) and LC99T(IA) send
// and accept them. Every layout here is from "Quectel LC29T(AA)&LC99T(IA) GNSS Protocol
// Specification" V1.0 (2023-02-09), cited below as [PS] with its section; a message that
// document does not lay out is read with the generic `as_proprietary` (proprietary.hpp).
//
// These sentences exceed NMEA's 82 characters ($PSTMPPSDATA is about 120): frame them with
// a `basic_framer<256>`.
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

#include <vtr/nmea/fields.hpp>
#include <vtr/nmea/proprietary.hpp>
#include <vtr/nmea/sentences.hpp>
#include <vtr/nmea/writer.hpp>

namespace vtr::nmea {

// ---- Output messages ----

// $PSTMPPSDATA [PS 2.3.8]: the PPS manager's configuration and the data of one pulse.
// <OnOff>,<PPS_Valid>,<SyncValid>,<OutMode>,<RefTime>,<RefConst>,<PulseDuration>,
// <PulseDelay>,<GPS_Delay>,<GLONASS_Delay>,<BDS_Delay>,<GalileoDelay>,<InvertedPolarity>,
// <FixCond>,<SatTh>,<ElevMask>,<ConstMask>,<RefSec>,<FixStatus>,<UsedSats>,
// <GPS_UTC_DeltaS>,<GPS_UTC_DeltaNs>,<GLONASS_UTC_DeltaNs>,<GalileoUTC_DeltaNs>,
// <QuantizationError>,<PPS_ClockFreq>,<TcxoClockFreq>,<BDS_UTC_DeltaTime_S>
// (the synopsis omits the comma before the last field; the example has it, and a sentence
// without the last field is accepted).
//
// `ref_second` is "the second to which the reported PPS data is applied" in the reference
// timescale. Its range is not documented (the example shows 32), and receivers have been
// seen to skip a second (Quectel forum thread 55938: RefSec jumps by 2 when a message is
// missing): nothing here assumes consecutive seconds, and a consumer must not either.
// The sign convention of `quantization_error_s` and the pulse it applies to are not
// documented [PS 2.3.8].
struct pstm_ppsdata {
  std::optional<std::uint8_t> on_off;            // 0 off, 1 on
  std::optional<std::uint8_t> pps_valid;         // 0 invalid, 1 valid
  std::optional<std::uint8_t> sync_valid;        // 0 invalid, 1 valid
  std::optional<std::uint8_t> out_mode;          // 0 every second, 1 even, 2 odd
  std::optional<std::uint8_t> ref_time;          // 0 UTC, 1 GPS, ... 9 (pstm_ref_time)
  std::optional<std::uint8_t> ref_constellation; // 0 GPS, 1 GLONASS, 3 Galileo, 7 BDS
  std::optional<decimal> pulse_duration_s;
  std::optional<decimal> pulse_delay_ns;
  std::optional<decimal> gps_delay_ns;
  std::optional<decimal> glonass_delay_ns;
  std::optional<decimal> bds_delay_ns;
  std::optional<decimal> galileo_delay_ns;
  std::optional<std::uint8_t> inverted_polarity; // 0 no, 1 yes
  std::optional<std::uint8_t> fix_condition;     // 0 or 1 no fix, 2 2D, 3 3D
  std::optional<std::uint8_t> satellite_threshold;
  std::optional<std::uint8_t> elevation_mask_deg;
  std::optional<std::uint32_t> constellation_mask; // bit 0 GPS, 1 GLONASS, 2 QZSS, 3 Galileo,
                                                   // 7 BDS, 11 GPS L5, 12 E5a, 14 B2a
  std::optional<std::uint32_t> ref_second;
  std::optional<std::uint8_t> fix_status; // 1 no fix, 3 3D fix
  std::optional<std::uint8_t> used_satellites;
  std::optional<std::int32_t> gps_utc_delta_s; // leap seconds
  std::optional<decimal> gps_utc_delta_ns;
  std::optional<decimal> glonass_utc_delta_ns;
  std::optional<decimal> galileo_utc_delta_ns;
  std::optional<decimal> quantization_error_s; // "5.191e-09" is {5191, 12}
  std::optional<decimal> pps_clock_hz;
  std::optional<decimal> tcxo_clock_hz;
  std::optional<std::int32_t> bds_utc_delta_s;
};

// $PSTMUTC [PS 2.3.14]: <UTC_Time>,<UTC_Date ddmmyyyy>,<UTC_TimeStamp>,<GPS_UTC_Leap>,
// <GPS_UTC_Validity>. The time stamp is "UTC time expressed as number of seconds since
// January 6th, 1980".
struct pstm_utc {
  std::optional<utc_time> time;
  std::optional<civil_date> date;
  std::optional<std::uint64_t> timestamp_s;
  std::optional<std::int32_t> gps_utc_leap_s;
  std::optional<std::uint8_t> leap_validity; // 0 invalid, 1 read from NVM, 2 valid
};

// $PSTMPOSHOLD [PS 2.3.9]: <OnOff>,<Lat ddmm.mmmmmm>,<N/S>,<Lon dddmm.mmmmmm>,<E/W>,<Alt m>.
struct pstm_poshold {
  std::optional<std::uint8_t> on_off; // 0 disabled, 1 enabled
  std::optional<coordinate> latitude;
  std::optional<coordinate> longitude;
  std::optional<decimal> altitude_m; // above mean sea level
};

// Replies to $PSTMPPS [PS 2.3.7]: $PSTMPPSOK,2,<CmdType> after a SET, $PSTMPPSERROR after a
// failed SET or GET. (GET replies repeat "$PSTMPPS,1,<CmdType>,..." with per-command
// fields; read those with `as_proprietary`.)
struct pstm_pps_reply {
  bool ok = false;
  std::optional<std::uint8_t> mode;     // 2 (SET) in an OK
  std::optional<std::uint8_t> cmd_type; // the command acknowledged
};

constexpr decoded<pstm_ppsdata> decode_pstm_ppsdata(const parsed& p) noexcept {
  field_reader r(p.fields);
  pstm_ppsdata o;
  if (!is_proprietary(p, "STM", "PPSDATA")) {
    r.fail_address(errc::wrong_sentence);
    return r.result(o);
  }
  if (!require_fields(p, 27, r))
    return r.result(o);
  using detail::narrow;
  o.on_off = narrow<std::uint8_t>(r.next(parse_uint, 1u));
  o.pps_valid = narrow<std::uint8_t>(r.next(parse_uint, 1u));
  o.sync_valid = narrow<std::uint8_t>(r.next(parse_uint, 1u));
  o.out_mode = narrow<std::uint8_t>(r.next(parse_uint, 2u));
  o.ref_time = narrow<std::uint8_t>(r.next(parse_uint, 9u));
  o.ref_constellation = narrow<std::uint8_t>(r.next(parse_uint, 255u));
  o.pulse_duration_s = r.next(parse_scientific);
  o.pulse_delay_ns = r.next(parse_scientific);
  o.gps_delay_ns = r.next(parse_scientific);
  o.glonass_delay_ns = r.next(parse_scientific);
  o.bds_delay_ns = r.next(parse_scientific);
  o.galileo_delay_ns = r.next(parse_scientific);
  o.inverted_polarity = narrow<std::uint8_t>(r.next(parse_uint, 1u));
  o.fix_condition = narrow<std::uint8_t>(r.next(parse_uint, 3u));
  o.satellite_threshold = narrow<std::uint8_t>(r.next(parse_uint, 255u));
  o.elevation_mask_deg = narrow<std::uint8_t>(r.next(parse_uint, 90u));
  o.constellation_mask = r.next(parse_uint, 999'999'999u);
  o.ref_second = r.next(parse_uint, 999'999'999u);
  o.fix_status = narrow<std::uint8_t>(r.next(parse_uint, 3u));
  o.used_satellites = narrow<std::uint8_t>(r.next(parse_uint, 255u));
  o.gps_utc_delta_s = r.next(parse_int, -999, 999);
  o.gps_utc_delta_ns = r.next(parse_scientific);
  o.glonass_utc_delta_ns = r.next(parse_scientific);
  o.galileo_utc_delta_ns = r.next(parse_scientific);
  o.quantization_error_s = r.next(parse_scientific);
  o.pps_clock_hz = r.next(parse_scientific);
  o.tcxo_clock_hz = r.next(parse_scientific);
  if (r.has_more())
    o.bds_utc_delta_s = r.next(parse_int, -999, 999);
  return r.result(o);
}

// ddmmyyyy, checked against the calendar.
constexpr field_value<civil_date> parse_long_date(std::string_view s) noexcept {
  if (s.empty())
    return std::nullopt;
  unsigned d = 0;
  unsigned m = 0;
  unsigned y = 0;
  if (s.size() != 8 || !detail::digits(s, 0, 2, d) || !detail::digits(s, 2, 2, m) ||
      !detail::digits(s, 4, 4, y))
    return std::unexpected(errc::bad_value);
  if (m < 1 || m > 12 || d < 1 || d > days_in_month(y, m))
    return std::unexpected(errc::out_of_range);
  return civil_date{static_cast<std::uint16_t>(y), static_cast<std::uint8_t>(m),
                    static_cast<std::uint8_t>(d)};
}

constexpr decoded<pstm_utc> decode_pstm_utc(const parsed& p) noexcept {
  field_reader r(p.fields);
  pstm_utc o;
  if (!is_proprietary(p, "STM", "UTC")) {
    r.fail_address(errc::wrong_sentence);
    return r.result(o);
  }
  if (!require_fields(p, 5, r))
    return r.result(o);
  o.time = r.next(parse_time);
  o.date = r.next(parse_long_date);
  o.timestamp_s = r.next(parse_uint64);
  o.gps_utc_leap_s = r.next(parse_int, -999, 999);
  o.leap_validity = detail::narrow<std::uint8_t>(r.next(parse_uint, 2u));
  return r.result(o);
}

constexpr decoded<pstm_poshold> decode_pstm_poshold(const parsed& p) noexcept {
  field_reader r(p.fields);
  pstm_poshold o;
  if (!is_proprietary(p, "STM", "POSHOLD")) {
    r.fail_address(errc::wrong_sentence);
    return r.result(o);
  }
  if (!require_fields(p, 6, r))
    return r.result(o);
  o.on_off = detail::narrow<std::uint8_t>(r.next(parse_uint, 1u));
  o.latitude = detail::coord(r, false);
  o.longitude = detail::coord(r, true);
  o.altitude_m = r.next(parse_decimal);
  return r.result(o);
}

constexpr decoded<pstm_pps_reply> decode_pstm_pps_reply(const parsed& p) noexcept {
  field_reader r(p.fields);
  pstm_pps_reply o;
  if (is_proprietary(p, "STM", "PPSERROR")) {
    return r.result(o);
  }
  if (!is_proprietary(p, "STM", "PPSOK")) {
    r.fail_address(errc::wrong_sentence);
    return r.result(o);
  }
  if (!require_fields(p, 2, r))
    return r.result(o);
  o.ok = true;
  o.mode = detail::narrow<std::uint8_t>(r.next(parse_uint, 2u));
  o.cmd_type = detail::narrow<std::uint8_t>(r.next(parse_uint, 255u));
  return r.result(o);
}

// ---- Commands ----

// <CmdType> of $PSTMPPS [PS 2.3.7].
enum class pstm_pps_cmd : std::uint8_t {
  on_off = 1,
  out_mode = 2,
  pulse_delay = 4,
  pulse_duration = 5,
  pulse_polarity = 6,
  pulse_data = 7,
  fix_condition = 8,
  sat_threshold = 9,
  elevation_mask = 10,
  constellation_mask = 11,
  timing_data = 12,
  position_hold_data = 13,
  auto_hold_samples = 14,
  traim = 15,
  traim_used = 16,
  traim_residuals = 17,
  traim_removed = 18,
  reference_time = 19,
  constellation_rf_delay = 20,
};

using write_result = std::expected<std::string_view, write_error>;

// $PSTMPPS,2,<CmdType>,<params...>: a SET. The parameters of each command type are in
// [PS 2.3.7.8 to 2.3.7.23]; each is written by `writer::field` (integers, decimals,
// strings such as "1.5E-8", characters). "Configurations are not saved after resetting."
template <class... A>
constexpr write_result write_pstm_pps_set(std::span<char> out, pstm_pps_cmd cmd,
                                          const A&... params) noexcept {
  writer w(out);
  w.address("PSTMPPS").field(2u).field(static_cast<unsigned>(cmd));
  (w.field(params), ...);
  return w.finish();
}

// $PSTMPPS,1,<CmdType>: a GET [PS 2.3.7.1 to 2.3.7.7].
constexpr write_result write_pstm_pps_get(std::span<char> out, pstm_pps_cmd cmd) noexcept {
  writer w(out);
  w.address("PSTMPPS").field(1u).field(static_cast<unsigned>(cmd));
  return w.finish();
}

// $PSTMSAVEPAR [PS 2.3.5]: saves the configuration block to NVM; replies
// $PSTMSAVEPAROK or $PSTMSAVEPARERROR.
constexpr write_result write_pstm_savepar(std::span<char> out) noexcept {
  writer w(out);
  w.address("PSTMSAVEPAR");
  return w.finish();
}

// $PSTMRESTOREPAR [PS 2.3.6]: restores factory parameters (takes effect after a reboot).
constexpr write_result write_pstm_restorepar(std::span<char> out) noexcept {
  writer w(out);
  w.address("PSTMRESTOREPAR");
  return w.finish();
}

// $PSTMSETPAR,<fields...>. [PS] uses it but does not document its fields ("contact
// Quectel"): the fields are written as given. `write_pstm_output` writes the documented
// message enables.
template <class... A>
constexpr write_result write_pstm_setpar(std::span<char> out, const A&... fields) noexcept {
  writer w(out);
  w.address("PSTMSETPAR");
  (w.field(fields), ...);
  return w.finish();
}

// The messages [PS] shows how to enable and disable, with the $PSTMSETPAR fields it gives
// for each: "$PSTMSETPAR,32,<group>,0,<1 enable | 2 disable>,0x<mask>". The change takes
// effect after $PSTMSAVEPAR and a restart.
enum class pstm_output : std::uint8_t {
  rmc,     // [PS 2.2.1] group 3, 0x40
  gga,     // [PS 2.2.2] group 3, 0x2
  gsv,     // [PS 2.2.3] group 3, 0x80000
  gsa,     // [PS 2.2.4] group 3, 0x4
  vtg,     // [PS 2.2.5] group 3, 0x10
  gll,     // [PS 2.2.6] group 3, 0x100000
  ppsdata, // [PS 2.3.8] group 3, 0x200000
  poshold, // [PS 2.3.9] group 3, 0x4000000
  utc,     // [PS 2.3.14] group 6, 0x4
};

constexpr write_result write_pstm_output(std::span<char> out, pstm_output m, bool enable) noexcept {
  unsigned group = 3;
  std::uint64_t mask = 0;
  switch (m) {
  case pstm_output::rmc:
    mask = 0x40;
    break;
  case pstm_output::gga:
    mask = 0x2;
    break;
  case pstm_output::gsv:
    mask = 0x80000;
    break;
  case pstm_output::gsa:
    mask = 0x4;
    break;
  case pstm_output::vtg:
    mask = 0x10;
    break;
  case pstm_output::gll:
    mask = 0x100000;
    break;
  case pstm_output::ppsdata:
    mask = 0x200000;
    break;
  case pstm_output::poshold:
    mask = 0x4000000;
    break;
  case pstm_output::utc:
    group = 6;
    mask = 0x4;
    break;
  }
  return write_pstm_setpar(out, 32u, group, 0u, enable ? 1u : 2u, hex_field{mask});
}

} // namespace vtr::nmea
