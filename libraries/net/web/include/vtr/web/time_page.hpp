// The NTP clock as text (decision 0108 amendment A2): the time a handler answers, and the status
// page (`/ntp` in examples/hello-web) that shows the service's state the way chrony's `tracking`
// and `sources` do: the system's offset, jitter, frequency, stratum, root delay and dispersion, and
// per source its reach, poll (a RATE kiss lengthens it), offset, delay, jitter, kisses received and
// selection state, with the pool's replacements and counters. Its "synchronized" line is the
// clock's, the one a handler reads: "yes" exactly while `wall_clock::now()` is `synchronized`, from
// the first adjustment, a step included, until the holdover ends; "no, past holdover" after that;
// "no" before (the RTC's time, or none). Its stratum and leap are the system's once the discipline
// has an update, before that the clock's from its last adjustment (`wall_time`); its "time" line is
// the reading with its quality, as /now shows it (format_time). "last update" and "updates" show
// the discipline's own count. Plain text, written into the request's arena; the JSON form is
// web-json's `vtr/web/time_json.hpp`, which writes servers with format_server too. Numbers are
// fixed point, formatted with integer arithmetic (no printf: an image has none).
#pragma once

#include <cstddef>
#include <span>
#include <string_view>

#include <vtr/web/bind.hpp>
#include <vtr/web/wall_clock.hpp>

namespace vtr::web {

// The most text time_status_page writes (eight sources and eight replacements fit).
inline constexpr std::size_t time_page_max = 4096;

// "2026-12-15T10:20:30.123Z (NTP, stratum 2)\n": the reading's UTC time to the millisecond
// (RFC 3339) and its quality: "(RTC, not synchronized)", "(NTP, stratum N)" or "(NTP, past
// holdover)"; in `out`, empty when it does not fit (at most 49 bytes for years 0 to 9999).
[[nodiscard]] std::string_view format_time(const wall_time& time, std::span<char> out) noexcept;
// As above, in `scratch` (the request's arena).
// Throws: `vtr::out_of_space` (`errc::no_space`) when the arena has no room for it (the
// host's handler room is too small: a 500, not an empty 200).
[[nodiscard]] std::string_view format_time(const wall_time& time, arena& scratch);

// A source's server as the status page writes it, in `out`: an IPv4 one (a mapped address)
// dotted ("192.0.2.1:123"), any other bracketed ("[2001:db8::1]:123"); its length.
// vtr/web/time_json.hpp writes servers with it too.
[[nodiscard]] std::size_t format_server(const io::ipv6_endpoint& server,
                                        std::span<char, io::ipv6_endpoint::text_max> out) noexcept;

// The system's variables as the clock reports them, the page's and the JSON form's alike
// (decision 0108 amendment A5): `synchronized` exactly while `status.now` is (from the
// first step, before the discipline's first update too); while ntp's system is not
// synchronized (before that update, or with no system peer) and the clock is set, the stratum
// and leap are the clock's from its last adjustment; the rest is ntp's.
[[nodiscard]] vtr::ntp::system_snapshot clock_system(const time_status& status) noexcept;

// The status page's text for `status` (the header comment) in `out`, cut at a line
// boundary when it does not fit.
[[nodiscard]] std::string_view format_status(const time_status& status,
                                             std::span<char> out) noexcept;

// A handler: `clock`'s status page in the request's arena (time_page_max bytes). Route it
// as `web::get<"/ntp", web::time_status_page>`.
// Throws: `vtr::out_of_space` (`errc::no_space`) when the arena has no room for the page.
[[nodiscard]] std::string_view time_status_page(wall_clock& clock, arena& scratch);

} // namespace vtr::web
