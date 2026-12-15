// The event log a web host keeps for an application that asks for it (decision 0108 items
// 24 and 25): the option `web::event_log` (or `web::event_log_at<level>` for another
// minimum level), and `host_events`, the logger every host builds over its own sinks with
// one function per event its seams report:
//
//   dhcp  address(addr, dns), address_lost()     the UEFI host's lease bound or given up
//         ipv6_dns(server)                       a DNS server from DHCPv6 (web::ipv6)
//   net   link(up)                               the UEFI host's carrier changes
//         ipv6_address(addr, usable)             an IPv6 address usable or gone (web::ipv6)
//   dns   answered(name, type, answer)           each lookup, from the resolvers
//   http  request(head, status, took),           each request, through logged_handler
//         request_failed(head, took)             (request_log.hpp); a throw is an error
//   tls   handshake(name, alpn),                 each HTTPS handshake, from https_server
//         handshake_failed(has_alert, alert, from_peer)
//   ntp   ntp_adjusted(adjustment, offset, stratum)   the NTP service's (web::ntp) clock
//         ntp_association(event, server)         a source's state change or kiss
//         ntp_pool(replaced, server, why)        a source added from the pool or replaced
//         ntp_seeded(seed)                       the clock seeded from the RTC, or why not
//   mdns  mdns_state(state, hostname, wanted)    the responder's (web::mdns) state changes
//
// The resolvers, the NTP service, the HTTPS server and the mDNS part call them through
// their `Reports` (reports.hpp), which the host points at these events.
//
// The levels: a request answered 2xx or 3xx is info, 4xx notice, 5xx warning, a throw an
// error; a lookup that found an address info, and one whose name has no records of the type
// asked (no data: an IPv6-only name's A, an IPv4-only name's AAAA) info, any other answer a
// warning; a handshake info,
// a failed one a warning; a lease info, losing it or the carrier a warning; an IPv6 address
// or DHCPv6 DNS server info, an address gone a warning; a step info, a
// slew debug, a refused adjustment a warning; a source selected or combined info, one
// unreachable, refused or a falseticker a warning, other states debug; a kiss a
// warning; a source added info, replaced notice; the clock seeded from the RTC info, an
// RTC unread or refused a warning; an mDNS state info, probing a name other
// than the one asked for (a conflict renamed it) a warning.
//
// The status line (`format_status`) shows the NTP state as of the last adjustment
// (`ntp_status`): the clock's offset after it (near zero after a step), the stratum and its
// age. The step's size is in the "clock stepped by" line only.
//
// Which sinks, and where the drain runs, are the host's (its <vtr/web_host/host_log.hpp>):
// the serial console and the display on the images, stderr on Linux, a recording in the
// twin. Every call is noexcept and never fails its caller (log's rule); a host part calls
// them on its core only.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/dns/resolver.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/address.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/text.hpp>
#include <vtr/ntp/discipline.hpp>
#include <vtr/ntp/pool.hpp>
#include <vtr/ntp/snapshot.hpp>
#include <vtr/time/time.hpp>
#include <vtr/timebase/instant.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/rtc_seed.hpp>

namespace vtr::web {

// The option (a host_option, decision 0104): the host logs its events at `Min` and above.
template <log::level Min>
struct event_log_at {
  static constexpr web_host::option_needs needs{};
  static constexpr bool logs_events = true; // how a host finds it among the options
  static constexpr log::level min_level = Min;
};
// The event log at info and above: `web::run<Api>(state, web::event_log{})`.
using event_log = event_log_at<log::level::info>;

} // namespace vtr::web

namespace vtr::web_host {

// The logger's configuration for an event_log_at<Min>: log's defaults with its level.
template <log::level Min>
struct event_config : log::config {
  static constexpr log::level min_level = Min;
};

// The NTP state the status line shows, as of the last adjustment (host_events::ntp_status).
struct ntp_sync {
  bool synchronized = false; // an adjustment has been applied
  std::uint8_t stratum = 0;  // the system's at the last adjustment (0: not known, as after a step)
  time::duration offset{};   // the clock's offset after it (server minus local), not its size
  time::duration ago{};      // since then
};

// The status line's text the hosts with a display show (`format_status`): the IPv4
// address, or without one the global IPv6 address `v6` (web::ipv6; unspecified: none), or
// "no address"; the uptime as H:MM:SS, the requests served, and the NTP state:
// "ntp not synchronized", or the stratum (when known), the clock's offset and the seconds
// since the last adjustment ("ntp stratum 2  offset -1.234 ms  synced 12 s ago"). One
// address, so the line fits a 100-column display. Mirrored in
// examples/hello-web/tests/hello_qemu_test.py (STATUS_LINE): change both.
inline std::string_view format_status(std::span<char> out, io::ipv4_address address,
                                      time::duration up, std::uint64_t requests,
                                      const ntp_sync& ntp, io::ipv6_address v6 = {}) noexcept {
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
  const std::uint64_t seconds = up.ns > 0 ? static_cast<std::uint64_t>(up.ns) / 1'000'000'000 : 0;
  text.write("  up ");
  log::write_unsigned(text, seconds / 3600);
  text.write(":");
  log::write_unsigned(text, seconds / 600 % 6);
  log::write_unsigned(text, seconds / 60 % 10);
  text.write(":");
  log::write_unsigned(text, seconds / 10 % 6);
  log::write_unsigned(text, seconds % 10);
  text.write("  requests ");
  log::write_unsigned(text, requests);
  if (!ntp.synchronized) {
    text.write("  ntp not synchronized");
    return text.text();
  }
  text.write("  ntp");
  if (ntp.stratum != 0) {
    text.write(" stratum ");
    log::write_unsigned(text, ntp.stratum);
  }
  text.write("  offset ");
  log::write_duration(text, ntp.offset.ns);
  text.write("  synced ");
  log::write_unsigned(text,
                      ntp.ago.ns > 0 ? static_cast<std::uint64_t>(ntp.ago.ns) / 1'000'000'000 : 0);
  text.write(" s ago");
  return text.text();
}

// The logger of `Option` (an event_log_at) over `Sinks` (a log::sinks<...>) and the host's
// events (the header comment). Neither copied nor moved: the host's reports point at it.
template <class Option, class Sinks>
class host_events {
public:
  using logger_type = log::logger<event_config<Option::min_level>, Sinks>;

  // `clock` stamps the records and times the requests; it must outlive this.
  host_events(time::clock_ref clock, Sinks sinks) noexcept : lg_(clock, std::move(sinks)) {}
  host_events(const host_events&) = delete;
  host_events& operator=(const host_events&) = delete;

  [[nodiscard]] logger_type& logger() noexcept { return lg_; }
  [[nodiscard]] time::instant now() const noexcept { return lg_.clock().now(); }
  // Requests reported since construction (failed ones included).
  [[nodiscard]] std::uint64_t requests() const noexcept { return requests_; }
  // The last NTP adjustment, as the status line shows it at `now`.
  [[nodiscard]] ntp_sync ntp_status(time::instant at) const noexcept {
    ntp_sync out = sync_;
    if (out.synchronized)
      out.ago = at - synced_at_;
    return out;
  }

  void address(io::ipv4_address addr, io::ipv4_address dns_server) noexcept {
    lg_.template info<log::cat::dhcp, "address {addr}, DNS server {dns}">(addr, dns_server);
  }
  void address_lost() noexcept { lg_.template warning<log::cat::dhcp, "address given up">(); }
  // An IPv6 address of the interface became usable (DAD passed: SLAAC's, DHCPv6's, the
  // link-local one) or stopped being so (expired, removed, found duplicate).
  void ipv6_address(const io::ipv6_address& addr, bool usable) noexcept {
    if (usable)
      lg_.template info<log::cat::net, "IPv6 address {addr}">(addr);
    else
      lg_.template warning<log::cat::net, "IPv6 address {addr} gone">(addr);
  }
  // A DNS server DHCPv6 named (RFC 8415 21.1; RFC 3646's option 23).
  void ipv6_dns(const io::ipv6_address& server) noexcept {
    lg_.template info<log::cat::dhcp, "DHCPv6 DNS server {dns}">(server);
  }
  void link(bool up) noexcept {
    if (up)
      lg_.template info<log::cat::net, "link up">();
    else
      lg_.template warning<log::cat::net, "link down">();
  }

  void answered(const char* name, std::uint16_t type, const dns::result& answer) noexcept {
    const std::string_view asked = name != nullptr ? std::string_view(name) : std::string_view();
    if (answer.code == dns::status::ok && answer.count > 0 && type == dns::type_a)
      lg_.template info<log::cat::dns, "{name} → {addr}">(asked, answer.v4(0));
    else if (answer.code == dns::status::ok && answer.count > 0 && type == dns::type_aaaa)
      lg_.template info<log::cat::dns, "{name} → {addr}">(asked, answer.v6(0));
    else if (answer.code == dns::status::no_data) // the name has none of this family: no fault
      lg_.template info<log::cat::dns, "{name}: {answer}">(asked, describe(answer.code));
    else
      lg_.template warning<log::cat::dns, "{name}: {answer}">(asked, describe(answer.code));
  }

  void request(const http::request_head& head, std::uint16_t status, time::duration took) noexcept {
    ++requests_;
    if (status >= 500)
      lg_.template warning<log::cat::http, request_text>(head.method, head.target,
                                                         head.version_minor, status, took);
    else if (status >= 400)
      lg_.template notice<log::cat::http, request_text>(head.method, head.target,
                                                        head.version_minor, status, took);
    else
      lg_.template info<log::cat::http, request_text>(head.method, head.target, head.version_minor,
                                                      status, took);
  }
  void request_failed(const http::request_head& head, time::duration took) noexcept {
    ++requests_;
    lg_.template error<log::cat::http, "{method} {target} HTTP/1.{minor} threw: 500 {took}">(
        head.method, head.target, head.version_minor, took);
  }

  // `server_name` is tls::server's: the configured name the client asked for, always empty
  // on the hosts, whose servers configure none (they serve any name), so it is not shown;
  // the name the client sent is not kept past its ClientHello.
  void handshake(std::string_view /*server_name*/, std::string_view alpn) noexcept {
    lg_.template info<log::cat::tls, "handshake, ALPN {alpn}">(
        alpn.empty() ? std::string_view("(none)") : alpn);
  }
  void handshake_failed(bool has_alert, std::uint8_t alert, bool from_peer) noexcept {
    if (!has_alert)
      lg_.template warning<log::cat::tls, "handshake failed without an alert">();
    else if (from_peer)
      lg_.template warning<log::cat::tls, "handshake failed: the client's alert {alert}">(alert);
    else
      lg_.template warning<log::cat::tls, "handshake failed: alert {alert} sent">(alert);
  }

  // `offset_s`: the clock's offset after the adjustment (s: the combined offset, less the
  // step when it stepped), which the status line shows; the step's size is `made.step`,
  // which only the log line shows. `stratum`: the system's, 0 when not known (just after a
  // step).
  void ntp_adjusted(const ntp::adjustment& made, double offset_s, std::uint8_t stratum) noexcept {
    const time::duration offset{static_cast<std::int64_t>(offset_s * 1e9)};
    using kind = ntp::adjustment::kind;
    if (made.what == kind::stepped || made.what == kind::slewed) {
      sync_.synchronized = true;
      sync_.offset = offset;
      sync_.stratum = stratum;
      synced_at_ = now();
    }
    switch (made.what) {
    case kind::stepped:
      lg_.template info<log::cat::ntp, "clock stepped by {step}">(
          time::duration{static_cast<std::int64_t>(made.step * 1e9)});
      break;
    case kind::slewed:
      lg_.template debug<log::cat::ntp, "clock slewed, offset {offset}">(offset);
      break;
    case kind::held:
      lg_.template debug<log::cat::ntp, "adjustment held, offset {offset}">(offset);
      break;
    case kind::refused:
      lg_.template warning<log::cat::ntp, "adjustment refused, offset {offset}">(offset);
      break;
    }
  }
  void ntp_association(const ntp::association_event& event,
                       const io::ipv6_endpoint& server) noexcept {
    if (event.what == ntp::association_event::kind::kiss) {
      const std::uint32_t kiss = event.kiss_code;
      const char code[4] = {static_cast<char>(kiss >> 24), static_cast<char>(kiss >> 16),
                            static_cast<char>(kiss >> 8), static_cast<char>(kiss)};
      at_server<log::level::warning, "{server} sent the kiss {code}">(
          server, std::string_view(code, sizeof code));
      return;
    }
    const std::string_view from = ntp::name(event.from);
    const std::string_view to = ntp::name(event.to);
    switch (event.to) {
    case ntp::source_state::selected:
    case ntp::source_state::combined:
      at_server<log::level::info, "{server} {from} → {to}">(server, from, to);
      break;
    case ntp::source_state::unreachable:
    case ntp::source_state::refused:
    case ntp::source_state::falseticker:
      at_server<log::level::warning, "{server} {from} → {to}">(server, from, to);
      break;
    default:
      at_server<log::level::debug, "{server} {from} → {to}">(server, from, to);
      break;
    }
  }
  // The clock seeded from the RTC at boot, or why not (rtc_seed.hpp).
  void ntp_seeded(const rtc_seed& seed) noexcept {
    char text[24];
    const std::string_view when = utc_text(seed.unix_s, text);
    switch (seed.what) {
    case rtc_seed::outcome::seeded:
      lg_.template info<log::cat::ntp, "clock seeded from the RTC: {time}">(when);
      break;
    case rtc_seed::outcome::unreadable:
      lg_.template warning<log::cat::ntp,
                           "no time from the RTC ({why}): the clock starts unseeded">(seed.why);
      break;
    case rtc_seed::outcome::implausible:
      lg_.template warning<log::cat::ntp, "the RTC's {time} is implausible: not seeded">(when);
      break;
    }
  }

  void ntp_pool(bool replaced, const io::ipv6_endpoint& server, ntp::replace_reason why) noexcept {
    if (replaced)
      at_server<log::level::notice, "{server} replaced: {why}">(server,
                                                                std::string_view(ntp::name(why)));
    else
      at_server<log::level::info, "{server} added from the pool">(server);
  }

  // `state`: what the responder does now ("probing", "announcing", ...) for `hostname`;
  // `renamed`: a conflict made it other than the name asked for.
  void mdns_state(std::string_view state, std::string_view hostname, bool renamed) noexcept {
    if (renamed)
      lg_.template warning<log::cat::mdns, "{name}.local {state}: the name asked for was taken">(
          hostname, state);
    else
      lg_.template info<log::cat::mdns, "{name}.local {state}">(hostname, state);
  }

  // A lookup's status as the log shows it.
  [[nodiscard]] static constexpr std::string_view describe(dns::status code) noexcept {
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
      return "not a host name";
    case dns::status::no_resources:
      return "no resources";
    case dns::status::canceled:
      return "canceled";
    }
    return "unknown";
  }

private:
  // `unix_s` as "2026-12-15T10:20:30Z" in `out` (years 0 to 9999; others as "?").
  static std::string_view utc_text(std::int64_t unix_s, std::span<char, 24> out) noexcept {
    const std::int64_t days = unix_s >= 0 ? unix_s / 86400 : -((-unix_s + 86399) / 86400);
    const std::int64_t secs = unix_s - days * 86400;
    const timebase::civil_date d = timebase::civil_from_days(days);
    if (d.year < 0 || d.year > 9999)
      return "?";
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

  static constexpr log::message_text request_text{
      "{method} {target} HTTP/1.{minor} {status} {took}"};

  // A record in category ntp at L whose first field is `server`'s address (IPv4 when
  // mapped).
  template <log::level L, log::message_text S, class... A>
  void at_server(const io::ipv6_endpoint& server, const A&... args) noexcept {
    if (server.is_v4())
      lg_.template at<L, log::cat::ntp, S>(server.v4().address(), args...);
    else
      lg_.template at<L, log::cat::ntp, S>(server.address(), args...);
  }

  logger_type lg_;
  std::uint64_t requests_ = 0; // request and request_failed add one each
  ntp_sync sync_{};            // the last adjustment (`ago` unused); set by ntp_adjusted
  time::instant synced_at_{};  // when it was made; likewise
};

} // namespace vtr::web_host
