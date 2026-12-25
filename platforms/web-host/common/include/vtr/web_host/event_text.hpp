// Texts the event log (event_log.hpp's host_events) writes into its lines: a DNS lookup's
// status, a count's noun, and a UTC time in RFC 3339's form.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/dns/resolver.hpp>
#include <vtr/timebase/instant.hpp>

namespace vtr::web_host {

// A lookup's status as the log shows it (shorter than dns::describe's, for a line's state).
[[nodiscard]] constexpr std::string_view lookup_text(dns::status code) noexcept {
  switch (code) {
  case dns::status::ok:
    return "no address";
  case dns::status::no_such_name:
    return "no such name";
  case dns::status::no_data:
    return "no records of the type";
  case dns::status::server_failure:
    return "server failure";
  case dns::status::timed_out:
    return "timed out";
  case dns::status::no_servers:
    return "no server";
  case dns::status::bad_name:
  case dns::status::local_name: // no resolver here says it
    return "not a host name";
  case dns::status::no_resources:
    return "no resources";
  case dns::status::canceled:
    return "canceled";
  }
  return "unknown";
}

// The noun after a connection's count of requests: "1 request", "3 requests".
[[nodiscard]] constexpr std::string_view requests_noun(std::uint32_t count) noexcept {
  return count == 1 ? std::string_view("request") : std::string_view("requests");
}

// `unix_s` as "2026-12-15T10:20:30Z" in `out` (years 0 to 9999; others as "?").
inline std::string_view utc_text(std::int64_t unix_s, std::span<char, 24> out) noexcept {
  const std::int64_t days = unix_s >= 0 ? unix_s / 86400 : -((-unix_s + 86399) / 86400);
  const std::int64_t secs = unix_s - days * 86400;
  const timebase::civil_date d = timebase::civil_from_days(days);
  if (d.year < 0 || d.year > 9999)
    return "?";
  // Every part is a fixed two-digit field (RFC 3339 5.6), written in place.
  const auto two = [](char* at, std::int64_t v) {
    at[0] = static_cast<char>('0' + v / 10);
    at[1] = static_cast<char>('0' + v % 10);
  };
  two(out.data(), d.year / 100);
  two(out.data() + 2, d.year % 100);
  out[4] = '-';
  two(out.data() + 5, d.month);
  out[7] = '-';
  two(out.data() + 8, d.day);
  out[10] = 'T';
  two(out.data() + 11, secs / 3600);
  out[13] = ':';
  two(out.data() + 14, secs / 60 % 60);
  out[16] = ':';
  two(out.data() + 17, secs % 60);
  out[19] = 'Z';
  return {out.data(), 20};
}

} // namespace vtr::web_host
