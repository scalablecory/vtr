// The status line the web hosts with a display show over their event log (decision 0108
// item 26): `format_status`, and `ntp_sync`, the NTP state it shows, which
// host_events::ntp_status (event_log.hpp) gives. A pure formatter: no clock, no logger.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/io/address.hpp>
#include <vtr/log/console.hpp>
#include <vtr/log/text.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web_host {

// The NTP state the status line shows, as of the last adjustment (host_events::ntp_status).
struct ntp_sync {
  bool synchronized = false; // an adjustment has been applied
  std::uint8_t stratum = 0;  // the clock's at the last adjustment (0: not known, no system peer)
  time::duration offset{};   // the clock's offset after it (server minus local), not its size
  time::duration ago{};      // since then
  bool has_time = false;     // the clock gave a wall time (ntp_wall_time, ntp_rtc_time)
  std::int64_t unix_ns = 0;  // UTC at the status's instant, POSIX nanoseconds since 1970
};

// What the status line adds about NTP on a host whose clock may give an RTC's time, the
// hosts with web::ntp and a status line (host_events::ntp_marks_at): apart from ntp_sync,
// which every host with the event log keeps, so a host without such a clock carries none
// of it.
struct ntp_marks {
  bool approximate = false;     // the time is the RTC's, not NTP's (ntp_rtc_time)
  bool past_holdover = false;   // synchronized, but the last adjustment is past the holdover
  io::ipv6_address server{};    // the system peer last selected (IPv4 as mapped); none: unspecified
  std::uint32_t kiss_code = 0;  // a kiss-o'-death to show (status_kiss_shown); 0: none
  io::ipv6_address kiss_from{}; // who sent it (IPv4 as mapped)
};

// How long after it came a kiss stays on the line once the clock is synchronized (before,
// the last one stays: it may be why): long enough to be seen at a glance, as a RATE kiss
// in the middle of a burst of adjustments is not otherwise.
inline constexpr time::duration status_kiss_shown = time::seconds(600);

// The columns of the narrowest display (800 pixels at scale 1), which the line's fixed
// parts fit with one IPv4 address: format_status's default width.
inline constexpr std::size_t status_columns = 100;

namespace detail {
// Appends `lead` and `address` (IPv4 for a mapped one, else RFC 5952) when the line still
// fits `columns` with both; else nothing. Out of line: the server and the kiss share it,
// and with it one copy of the address formatting.
[[gnu::noinline]] inline void write_fitting(log::buffer_out& text, std::string_view lead,
                                            const io::ipv6_address& address,
                                            std::size_t columns) noexcept {
  char digits[48]; // io::format's RFC 5952 text is at most 45 characters
  const std::size_t n =
      address.is_v4_mapped() ? io::format(address.v4(), digits) : io::format(address, digits);
  if (text.text().size() + lead.size() + n > columns)
    return;
  text.write(lead);
  text.write(std::string_view(digits, n));
}
// Appends "  kiss CODE from ADDRESS" (each byte of the code outside printable ASCII as
// "?": a server chooses it) when `marks` holds a kiss and the line still fits `columns`.
inline void write_kiss(log::buffer_out& text, const ntp_marks& marks,
                       std::size_t columns) noexcept {
  if (marks.kiss_code == 0)
    return;
  char lead[] = "  kiss CODE from ";
  for (int i = 0; i < 4; ++i) {
    const auto c = static_cast<char>(marks.kiss_code >> (24 - 8 * i));
    lead[7 + i] = c >= '!' && c <= '~' ? c : '?';
  }
  write_fitting(text, std::string_view(lead, sizeof lead - 1), marks.kiss_from, columns);
}
} // namespace detail

// The status line's text the hosts with a display show (`format_status`): the IPv4
// address, or without one the global IPv6 address `v6` (web::ipv6; unspecified: none), or
// "no address"; the time, UTC as "HH:MM:SS UTC" once the NTP clock gave one
// (`ntp.has_time`), "~HH:MM:SS UTC" while it is the RTC's (`marks.approximate`), else the
// uptime as "up H:MM:SS"; the requests served, and the NTP state: "ntp not synchronized",
// or the stratum (when known), the clock's offset and the seconds since the last
// adjustment, and the server it was made from (`marks.server`) when known ("ntp stratum 2
// offset -1.234 ms  synced 12 s ago from 10.0.0.10"), or "past holdover" in place of that
// age and server once it is past the holdover (`marks.past_holdover`); then a kiss to show,
// if any (`marks.kiss_code`: "kiss RATE from 10.0.0.12"). One host address, so the
// rest fits a 100-column display (`status_columns`); the server and the kiss are shown only
// while the line still fits `columns` (the display's) and `out`, never cut. Mirrored in
// examples/hello-web/tests/hello_qemu_test.py (STATUS_LINE): change both.
inline std::string_view format_status(std::span<char> out, io::ipv4_address address,
                                      time::duration up, std::uint64_t requests,
                                      const ntp_sync& ntp, io::ipv6_address v6 = {},
                                      const ntp_marks& marks = {},
                                      std::size_t columns = status_columns) noexcept {
  columns = columns < out.size() ? columns : out.size();
  log::buffer_out text(out);
  text.write("vtr  ");
  if (address != io::ipv4_address{}) {
    char digits[16];
    text.write(std::string_view(digits, io::format(address, digits)));
  } else if (v6 != io::ipv6_address{}) {
    char digits[48]; // io::format's RFC 5952 text is at most 45 characters
    text.write(std::string_view(digits, io::format(v6, digits)));
  } else {
    text.write("no address");
  }
  const std::int64_t shown = ntp.has_time ? ntp.unix_ns : up.ns;
  const std::uint64_t seconds =
      shown > 0 ? static_cast<std::uint64_t>(shown) / 1'000'000'000 : 0; // before 1970: 0
  if (ntp.has_time) {
    const std::uint64_t of_day = seconds % 86'400;
    text.write(marks.approximate ? "  ~" : "  ");
    log::write_digits(text, of_day / 3600, 2);
    text.write(":");
    log::write_digits(text, of_day / 60 % 60, 2);
    text.write(":");
    log::write_digits(text, of_day % 60, 2);
    text.write(" UTC");
  } else {
    text.write("  up ");
    log::write_unsigned(text, seconds / 3600);
    text.write(":");
    log::write_digits(text, seconds / 60 % 60, 2);
    text.write(":");
    log::write_digits(text, seconds % 60, 2);
  }
  text.write("  requests ");
  log::write_unsigned(text, requests);
  if (!ntp.synchronized) {
    text.write("  ntp not synchronized");
    detail::write_kiss(text, marks, columns);
    return text.text();
  }
  text.write("  ntp");
  if (ntp.stratum != 0) {
    text.write(" stratum ");
    log::write_unsigned(text, ntp.stratum);
  }
  text.write("  offset ");
  log::write_duration(text, ntp.offset.ns);
  if (marks.past_holdover) {
    text.write("  past holdover");
    detail::write_kiss(text, marks, columns);
    return text.text();
  }
  text.write("  synced ");
  log::write_unsigned(text,
                      ntp.ago.ns > 0 ? static_cast<std::uint64_t>(ntp.ago.ns) / 1'000'000'000 : 0);
  text.write(" s ago");
  if (marks.server != io::ipv6_address{})
    detail::write_fitting(text, " from ", marks.server, columns);
  detail::write_kiss(text, marks, columns);
  return text.text();
}

} // namespace vtr::web_host
