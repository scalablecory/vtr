// The NTP clock as JSON (decision 0108 amendment A2): a `web::wall_clock` reading as a
// described type (`time_reading`), and the service's status (`web::time_status`, the value
// `web`'s text page renders) as a handler result written straight from that value, so a
// handler returns either and json.hpp answers `application/json`. The text forms are
// `web`'s time_page.hpp; a program that does not include this header links none of it.
//
// A reading, as /now answers it in examples/hello-web:
//   {"time":"2026-12-16T10:20:30.123Z","quality":"synchronized","stratum":2,
//    "offset_s":0.000123,"since_sync_s":12.5}
// `time` is UTC to the millisecond (RFC 3339, format_time's); `quality` names the `time_quality`
// ("rtc", "synchronized", "past_holdover"). `stratum`, `offset_s` and `since_sync_s` are the last
// adjustment's (wall_time's; the offset what a step left, not the step: decision 0108 amendment
// A5), absent from an `rtc` reading, which has none to claim (json writes an empty optional as no
// member).
//
// The status, the same values as the text page:
//   {"name":"pool.ntp.org","wanted":4,"time":{...a reading...},
//    "system":{"synchronized":true,"stratum":2,"leap":0,"poll_log2_s":6,"offset_s":...,
//              "jitter_s":...,"frequency_ppm":...,"root_delay_s":...,"root_dispersion_s":...,
//              "since_update_s":...,"system_peer":0,"sources":4,"steps":1,"updates":5},
//    "sources":[{"server":"10.0.0.10:123","state":"selected","reach":255,"stratum":1,
//                "leap":0,"poll_log2_s":6,"offset_s":...,"delay_s":...,"dispersion_s":...,
//                "jitter_s":...,"root_delay_s":...,"root_dispersion_s":...,"sent":9,
//                "accepted":9,"kisses":0,"since_added_s":...}],
//    "replaced":[{"server":"10.0.0.11:123","ago_s":...,"why":"refused"}],
//    "pool":{"lookups":1,"lookup_failures":0,"added":4,"replaced_unreachable":0,
//            "replaced_refused":0,"replaced_unselected":0,"duplicates":0,"held_out":0,
//            "short_answers":0,"unheld":0,"blocked":0}}
// Times are in seconds, the frequency correction in parts per million, a poll interval as its
// base-2 logarithm in seconds (RFC 5905's poll exponent); `system_peer` is an index into `sources`,
// `replaced` newest first. The system's `synchronized`, `stratum` and `leap` are the text page's,
// the clock's view (`web::clock_system`). Absent: `name` with no service, `time` with no reading,
// `since_update_s` and `system_peer` before the discipline's first update, and a source's
// `offset_s` to `jitter_s` before its filter has a sample. A server is written as the text page
// writes it (`format_server`).
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/json/bounded.hpp>
#include <vtr/json/fields.hpp>
#include <vtr/web/bind.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/wall_clock.hpp>

namespace vtr::web {

// The name `time_quality` has in JSON ("rtc", "synchronized", "past_holdover").
[[nodiscard]] constexpr std::string_view json_name(time_quality quality) noexcept {
  constexpr std::string_view names[] = {"rtc", "synchronized", "past_holdover"};
  return names[static_cast<std::size_t>(quality)];
}

// A wall_time as JSON (the header comment); `reading` makes one.
struct time_reading {
  // The longest RFC 3339 time a reading writes: years 0 to 9999, to the millisecond.
  static constexpr std::size_t time_max = 24;

  vtr::json::bounded<char, time_max> time;
  std::string_view quality; // json_name's, static text
  std::optional<std::uint32_t> stratum;
  std::optional<double> offset_s;
  std::optional<double> since_sync_s;

  static constexpr auto json =
      vtr::json::fields("time", &time_reading::time, "quality", &time_reading::quality, "stratum",
                        &time_reading::stratum, "offset_s", &time_reading::offset_s, "since_sync_s",
                        &time_reading::since_sync_s);
};

// `time` as JSON (the header comment). A time outside years 0 to 9999 (which a wall_clock
// does not give: its seed is bounded) leaves `time` empty.
[[nodiscard]] time_reading reading(const wall_time& time) noexcept;

namespace json_detail {
// Writes `status` as the response's JSON body (the header comment), or the 500 when it does
// not fit the response buffer.
void write_time_status(http::response& rs, const time_status& status) noexcept;
} // namespace json_detail

// A time_status as a handler result: 200, application/json (the header comment).
template <>
struct body_writer<time_status> {
  static constexpr bool enabled = true;
  static void write(http::response& rs, const time_status& status) noexcept {
    json_detail::write_time_status(rs, status);
  }
};

// A handler: `clock`'s status, answered as JSON. Route it beside the text page, each by the
// type a client accepts (RFC 9110 12.5.1; the text first, so that a client that prefers
// neither, a browser's `*/*` or no Accept at all, gets the text):
//   web::get<"/ntp", web::time_status_page, web::accepts<"text/plain">>,
//   web::get<"/ntp", web::time_status_json, web::accepts<"application/json">>
[[nodiscard]] time_status time_status_json(wall_clock& clock) noexcept;

} // namespace vtr::web
