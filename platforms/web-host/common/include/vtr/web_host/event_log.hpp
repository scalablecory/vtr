// The event log a web host keeps for an application that asks for it (decision 0108 items
// 24 and 25): the option `web::event_log` (or `web::event_log_at<level>` for another
// minimum level), and `host_events`, the logger every host builds over its own sinks with
// one function per event its seams report:
//
//   dhcp  address(addr, dns), address_lost()     the UEFI host's lease bound or given up
//         ipv6_dns(server)                       a DNS server from DHCPv6 (web::ipv6)
//   net   link(up)                               the UEFI host's carrier changes
//         ipv6_address(addr, usable)             an IPv6 address usable or gone (web::ipv6)
//         link_local(change)                     the IPv4 link-local address bound, lost
//                                                to a conflict, replaced by a lease or
//                                                dropped (web::link_local)
//   dns  answered(name, type, answer)           each lookup, from the resolvers
//   http  request(head, peer, status, took),     each request, through logged_handler
//         request_failed(head, peer, took)       (request_log.hpp); a throw is an error
//   tls   handshake(name, alpn),                 each HTTPS handshake, from https_server
//         handshake_failed(has_alert, alert, from_peer)
//   ntp   ntp_adjusted(adjustment, offset, stratum)   the NTP service's (web::ntp) clock
//         ntp_association(event, server)         a successful query, state change or kiss
//         ntp_ensemble(refined, count, offset, frequency) acquisition and later refinement
//         ntp_pool(replaced, server, why)        a source added from the pool or replaced
//         ntp_seeded(seed)                       the time from the RTC, or why none
//         ntp_rtc_time(unix_ns)                  (no line) lines and status show it, "~"
//         ntp_wall_time(unix_ns)                 (no line) lines and status show UTC from now
//   mdns  mdns_state(state, hostname, wanted)    the responder's (web::mdns) state changes
//         mdns_addresses(change, hostname)       the addresses it advertises changed (the
//                                                cause)
//
// The resolvers, the NTP service, the HTTPS server and the mDNS part call them through
// their `Reports` (reports.hpp), which the host points at these events.
//
// The levels: a request answered 2xx or 3xx is info, 4xx notice, 5xx warning, a throw an
// error; a lookup that found an address info, and one whose name has no records of the type
// asked (no data: an IPv6-only name's A, an IPv4-only name's AAAA) info, any other answer a
// warning; a handshake info,
// a failed one a warning; a lease info, losing it or the carrier a warning; an IPv6 address
// or DHCPv6 DNS server info, an address gone a warning; a link-local address lost to a
// conflict a warning, its other changes info; a step info, a
// slew debug, a refused adjustment a warning; a source selected or combined info, one
// unreachable, refused or a falseticker a warning, other states debug; a kiss a
// warning; a source added info, replaced notice; the time from the RTC info, an RTC unread
// or refused a warning, the move from its time to NTP's info; an mDNS state info, probing a
// name other
// than the one asked for (a conflict renamed it) a warning; the responder's addresses info
// after a change that only gained some, a warning after one that lost one.
//
// The status line (`format_status`) shows the NTP state as of the last adjustment
// (`ntp_status`): the clock's offset after it (near zero after a step), the stratum and its
// age ("past holdover" past it); with Rtc (the hosts with web::ntp and a status line) also
// the server it was made from and a recent kiss (`ntp_marks_at`). The step's size is in the
// "clock stepped by" line only.
// Once the clock has given a wall time, the status line's time and every line's time are
// UTC, not the uptime: from the RTC's time on, marked `~` until NTP's (decision 0108
// amendment A4).
//
// Which sinks, and where the drain runs, are the host's (its <vtr/web_host/host_log.hpp>):
// the serial console and the display on the images, stderr on Linux, a recording in the
// twin. Every call is noexcept and never fails its caller (log's rule); a host part calls
// them on its core only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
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
#include <vtr/web_host/link_local_option.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/request_line.hpp>
#include <vtr/web_host/rtc_seed.hpp>
#include <vtr/web_host/status_line.hpp>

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

// The logger of `Option` (an event_log_at) over `Sinks` (a log::sinks<...>) and the host's
// events (the header comment). With `Rtc`, the host's clock may give a real-time clock's
// time before NTP's (its NTP part seeds the clock: the UEFI and simulated hosts), and
// ntp_rtc_time shows it; without, that code and its state are absent. `Source` names where
// that time comes from in the lines about it (rtc_seed.hpp's always_rtc or a type with
// `name()`). Neither copied nor moved: the host's reports point at it.
template <class Option, class Sinks, bool Rtc = false, class Source = always_rtc>
class host_events : log::approximate_flag<Rtc> {
  // With Rtc, its `approximate`: utc_ is the RTC's (ntp_rtc_time sets it; ntp_wall_time
  // and NTP's first adjustment clear it). Without, an empty base.
  using rtc_mark = log::approximate_flag<Rtc>;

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
    if (utc_) {
      out.has_time = true;
      out.unix_ns = at.ns + utc_->ns;
    }
    return out;
  }
  // What the status line marks at `at` (with Rtc): the time is the RTC's, or the last
  // adjustment is older than `holdover` (web::ntp's .holdover_s); the system peer last
  // selected; the last kiss, while not synchronized (it may be why) or for
  // status_kiss_shown after it came.
  [[nodiscard]] ntp_marks ntp_marks_at(time::instant at, time::duration holdover) const noexcept
    requires Rtc
  {
    const bool kiss = !sync_.synchronized || at - peer_.kiss_at < status_kiss_shown;
    return {.approximate = utc_.has_value() && rtc_mark::approximate,
            .past_holdover = sync_.synchronized && at - synced_at_ > holdover,
            .server = peer_.server,
            .kiss_code = kiss ? peer_.kiss_code : 0,
            .kiss_from = peer_.kiss_from};
  }
  // UTC minus the logger's clock, as the NTP clock last gave it (ntp_wall_time, or
  // ntp_rtc_time's approximate one); none before.
  [[nodiscard]] const std::optional<time::duration>& utc_offset() const noexcept { return utc_; }

  // The NTP clock's UTC (`unix_ns`, POSIX nanoseconds) just after an adjustment: from now
  // on the status line shows it, and every sink with set_utc_offset (the console, the
  // display) prints the times of the lines logged from now on as UTC (log's console format;
  // a line logged before keeps the time it had, log::line_clock).
  void ntp_wall_time(std::int64_t unix_ns) noexcept {
    const time::instant at = now();
    const time::duration utc{unix_ns - at.ns};
    utc_ = utc;
    if constexpr (Rtc)
      rtc_mark::approximate = false;
    set_utc_offsets(utc, at, std::make_index_sequence<Sinks::count>{});
  }
  // The clock's time from the RTC (`unix_ns`, POSIX nanoseconds; wall_clock's `rtc`
  // quality), before NTP's: from now until ntp_wall_time the status line shows it marked
  // approximate ("~HH:MM:SS UTC"), and every sink with set_approximate_utc_offset prints
  // its lines' times so ("~HH:MM:SS.cc"); NTP's first adjustment then says how far the
  // RTC was off (ntp_adjusted).
  void ntp_rtc_time(std::int64_t unix_ns) noexcept
    requires Rtc
  {
    const time::instant at = now();
    const time::duration utc{unix_ns - at.ns};
    utc_ = utc;
    rtc_mark::approximate = true;
    set_approximate_utc_offsets(utc, at, std::make_index_sequence<Sinks::count>{});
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
  // The link-local part's change (native_link_local.hpp): "link-local address A bound", "...
  // lost to a conflict", "... given up for a lease", "... given up". One template at both
  // levels, so one logger call's code.
  void link_local(link_local_change change) noexcept {
    const std::string_view what = web_host::describe(change.event);
    if (change.event == link_local_event::lost)
      lg_.template warning<log::cat::net, link_local_text>(change.address, what);
    else
      lg_.template info<log::cat::net, link_local_text>(change.address, what);
  }
  void link(bool up) noexcept {
    if (up)
      lg_.template info<log::cat::net, "link up">();
    else
      lg_.template warning<log::cat::net, "link down">();
  }

  void answered(const char* name, std::uint16_t type, const dns::result& answer) noexcept {
    const std::string_view asked = name != nullptr ? std::string_view(name) : std::string_view();
    if (answer.code == dns::status::ok && answer.count > 0 && type == dns::type_a) {
      for (std::size_t i = 0; i < answer.count; ++i)
        lg_.template info<log::cat::dns, "{name} → {addr}">(asked, answer.v4(i));
    } else if (answer.code == dns::status::ok && answer.count > 0 && type == dns::type_aaaa) {
      for (std::size_t i = 0; i < answer.count; ++i)
        lg_.template info<log::cat::dns, "{name} → {addr}">(asked, answer.v6(i));
    } else if (answer.code == dns::status::no_data) // the name has none of this family: no fault
      lg_.template info<log::cat::dns, "{name}: {answer}">(asked, describe(answer.code));
    else
      lg_.template warning<log::cat::dns, "{name}: {answer}">(asked, describe(answer.code));
  }

  // A request line: the peer (a mapped IPv4 address as IPv4), the method, the target, the
  // version, the status and the time, fitted to the console (request_line.hpp).
  void request(const http::request_head& head, const io::ipv6_address& peer, std::uint16_t status,
               time::duration took) noexcept {
    ++requests_;
    if (status >= 500)
      request_line<log::level::warning, request_text>(head, peer, status_columns, took, status,
                                                      took);
    else if (status >= 400)
      request_line<log::level::notice, request_text>(head, peer, status_columns, took, status,
                                                     took);
    else
      request_line<log::level::info, request_text>(head, peer, status_columns, took, status, took);
  }
  void request_failed(const http::request_head& head, const io::ipv6_address& peer,
                      time::duration took) noexcept {
    ++requests_;
    request_line<log::level::error, "{peer} {method} {target} {version} threw: 500 {took}">(
        head, peer, threw_columns, took, took);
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
  // step). The first step or slew after ntp_rtc_time says the clock moved from the RTC's
  // time to NTP's, by the step (or for a slew, its offset): how far the RTC was off.
  void ntp_adjusted(const ntp::adjustment& made, double offset_s, std::uint8_t stratum) noexcept {
    const time::duration offset{static_cast<std::int64_t>(offset_s * 1e9)};
    using kind = ntp::adjustment::kind;
    if (made.what == kind::stepped || made.what == kind::slewed) {
      sync_.synchronized = true;
      sync_.offset = offset;
      sync_.stratum = stratum;
      synced_at_ = now();
      if constexpr (Rtc) {
        if (rtc_mark::approximate) { // ntp_wall_time, which follows, clears it
          const double moved = made.what == kind::stepped ? made.step : offset_s;
          about_source<log::level::info, "clock moved from the RTC's time to NTP's by {step}",
                       "clock moved from {source}'s time to NTP's by {step}">(
              time::duration{static_cast<std::int64_t>(moved * 1e9)});
          return;
        }
      }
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
  void ntp_ensemble(bool refined, std::size_t sources, double offset_s, double frequency) noexcept {
    lg_.template info<log::cat::ntp, "ensemble {phase}: {sources} contributors, offset {offset}, "
                                     "frequency correction {frequency} ppb">(
        refined ? std::string_view("refined") : std::string_view("acquired"), sources,
        time::duration{static_cast<std::int64_t>(offset_s * 1e9)},
        static_cast<std::int64_t>(frequency * 1e9));
  }
  void ntp_association(const ntp::association_event& event,
                       const io::ipv6_endpoint& server) noexcept {
    if (event.what == ntp::association_event::kind::queried) {
      at_server<log::level::info, "{server} queried">(server);
      return;
    }
    if (event.what == ntp::association_event::kind::kiss) {
      const std::uint32_t kiss = event.kiss_code;
      if constexpr (Rtc) {
        peer_.kiss_code = kiss;
        peer_.kiss_from = server.address();
        peer_.kiss_at = now();
      }
      const char code[4] = {static_cast<char>(kiss >> 24), static_cast<char>(kiss >> 16),
                            static_cast<char>(kiss >> 8), static_cast<char>(kiss)};
      at_server<log::level::warning, "{server} sent the kiss {code}">(
          server, std::string_view(code, sizeof code));
      return;
    }
    const std::string_view from = ntp::name(event.from);
    const std::string_view to = ntp::name(event.to);
    if constexpr (Rtc) {
      // The system peer: the adjustment just reported was made from it (the client reports
      // the selection after the reply's adjustment). Kept when it leaves the state: the last
      // adjustment was still made from it.
      if (event.to == ntp::source_state::selected)
        peer_.server = server.address();
    }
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
  // The time the clock took from the RTC (or what `Source` names) at boot, or why it took
  // none (rtc_seed.hpp).
  void ntp_seeded(const rtc_seed& seed) noexcept {
    char text[24];
    const std::string_view when = utc_text(seed.unix_s, text);
    switch (seed.what) {
    case rtc_seed::outcome::seeded:
      about_source<log::level::info, "time from the RTC: {time}, not synchronized",
                   "time from {source}: {time}, not synchronized">(when);
      break;
    case rtc_seed::outcome::unreadable:
      about_source<log::level::warning, "no time from the RTC ({why}): no time until NTP's",
                   "no time from {source} ({why}): no time until NTP's">(seed.why);
      break;
    case rtc_seed::outcome::implausible:
      about_source<log::level::warning, "the RTC's {time} is implausible: no time until NTP's",
                   "{source}'s {time} is implausible: no time until NTP's">(when);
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
  // The addresses the responder advertises changed (`Change`: an mdns::address_change, its
  // lists `now`, `added` and `lost` with `v4` and `v6`): the whole set it advertises now, a
  // line per address in its order (A first, then AAAA), numbered "k of n", each gained one
  // marked "added", then a line per address lost; "advertises no address" when none is
  // left:
  //
  //   W mdns vtr.local advertises 192.168.100.79 (1 of 2)
  //   W mdns vtr.local advertises fd00::1 (2 of 2, added)
  //   W mdns vtr.local no longer advertises fd00::2
  //
  // Every address is a field of its own (log's ipv4 and ipv6 types), so none is cut
  // whatever the hostname's length. The lines are one group (logger::room): all of them or,
  // when the ring cannot take them all, none, counted as drops. All at info when the
  // change only gained addresses, all at warning when it lost one. Logged before the
  // responder's next state, as its cause.
  template <class Change>
  void mdns_addresses(const Change& change, std::string_view hostname) noexcept {
    if (change.lost.v4.is_any() && change.lost.v6.empty())
      address_lines<log::level::info>(change, hostname);
    else
      address_lines<log::level::warning>(change, hostname);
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

  // Each sink that can show UTC (has set_utc_offset) does for the lines logged from `since`.
  template <std::size_t... I>
  void set_utc_offsets(time::duration utc, time::instant since,
                       std::index_sequence<I...> /*sinks*/) noexcept {
    (set_utc_offset_of(lg_.sinks().template get<I>(), utc, since), ...);
  }
  template <class S>
  static void set_utc_offset_of(S& sink, time::duration utc, time::instant since) noexcept {
    if constexpr (requires { sink.set_utc_offset(utc, since); })
      sink.set_utc_offset(utc, since);
    else
      static_assert(
          !requires { sink.set_utc_offset(utc); },
          "a sink's set_utc_offset takes (utc, since): the instant the offset holds "
          "from (log::line_clock)");
  }
  // Each sink that can mark an approximate UTC (has set_approximate_utc_offset) does for the
  // lines logged from `since`; the others keep what they show (a sink with Rtc's host takes
  // a marking one).
  template <std::size_t... I>
  void set_approximate_utc_offsets(time::duration utc, time::instant since,
                                   std::index_sequence<I...> /*sinks*/) noexcept {
    (set_approximate_utc_offset_of(lg_.sinks().template get<I>(), utc, since), ...);
  }
  template <class S>
  static void set_approximate_utc_offset_of(S& sink, time::duration utc,
                                            time::instant since) noexcept {
    if constexpr (requires { sink.set_approximate_utc_offset(utc, since); })
      sink.set_approximate_utc_offset(utc, since);
    else
      static_assert(
          !requires { sink.set_approximate_utc_offset(utc); },
          "a sink's set_approximate_utc_offset takes (utc, since): the instant the "
          "offset holds from (log::line_clock)");
  }

  static constexpr log::message_text request_text{
      "{peer} {method} {target} {version} {status} {took}"};
  // The mDNS address lines (mdns_addresses) at L: the set's, then the lost addresses'.
  template <log::level L, class Change>
  void address_lines(const Change& change, std::string_view hostname) noexcept {
    if constexpr (logger_type::template active<L, log::cat::mdns>) {
      const std::size_t held = (change.now.v4.is_any() ? 0 : 1) + change.now.v6.size();
      const std::size_t lost = (change.lost.v4.is_any() ? 0 : 1) + change.lost.v6.size();
      const std::size_t lines = (held == 0 ? 1 : held) + lost;
      if (lg_.room() < lines) {
        lg_.refuse(lines);
        return;
      }
      if (held == 0)
        lg_.template at<L, log::cat::mdns, "{name}.local advertises no address">(hostname);
      std::size_t k = 0;
      if (!change.now.v4.is_any())
        held_line<L>(hostname, change.now.v4, ++k, held, change.added.v4 == change.now.v4);
      for (const io::ipv6_address& each : change.now.v6) {
        bool gained = false;
        for (const io::ipv6_address& added : change.added.v6)
          gained = gained || added == each;
        held_line<L>(hostname, each, ++k, held, gained);
      }
      if (!change.lost.v4.is_any())
        lg_.template at<L, log::cat::mdns, lost_text>(hostname, change.lost.v4);
      for (const io::ipv6_address& each : change.lost.v6)
        lg_.template at<L, log::cat::mdns, lost_text>(hostname, each);
    }
  }
  // One address of the set (an io::ipv4_address or io::ipv6_address), the `place`th of
  // `held` (from 1).
  template <log::level L, class Address>
  void held_line(std::string_view hostname, const Address& address, std::size_t place,
                 std::size_t held, bool added) noexcept {
    if (added)
      lg_.template at<L, log::cat::mdns, "{name}.local advertises {addr} ({k} of {n}, added)">(
          hostname, address, place, held);
    else
      lg_.template at<L, log::cat::mdns, "{name}.local advertises {addr} ({k} of {n})">(
          hostname, address, place, held);
  }
  static constexpr log::message_text lost_text{"{name}.local no longer advertises {addr}"};
  // The link-local line (link_local): the address and what happened to it (describe).
  static constexpr log::message_text link_local_text{"link-local address {addr} {change}"};
  static constexpr std::size_t status_columns = 3; // "200"
  static constexpr std::size_t threw_columns = 10; // "threw: 500"

  // A request line at L: S's fields after the version are `rest` (the status and `took`, or
  // `took` alone for a throw, whose outcome is S's text; `outcome_columns` wide either
  // way); the method and then the target are shortened when the line would not fit
  // message_columns.
  template <log::level L, log::message_text S, class... Rest>
  void request_line(const http::request_head& head, const io::ipv6_address& peer,
                    std::size_t outcome_columns, time::duration took,
                    const Rest&... rest) noexcept {
    const std::string_view version = head.version_text();
    const std::size_t fixed = peer_columns(peer) + version.size() + outcome_columns +
                              duration_columns(took) + 5; // five spaces between six fields
    const fitted_text method(head.method, method_columns, log::text_capacity - version.size());
    const std::size_t used = fixed + method.columns();
    const fitted_text target(head.target, used < message_columns ? message_columns - used : 0,
                             log::text_capacity - version.size() - method.view().size());
    if (peer.is_v4_mapped())
      lg_.template at<L, log::cat::http, S>(peer.v4(), method.view(), target.view(), version,
                                            rest...);
    else
      lg_.template at<L, log::cat::http, S>(peer, method.view(), target.view(), version, rest...);
  }

  // A record in category ntp at L whose first field is `server`'s address (IPv4 when
  // mapped).
  template <log::level L, log::message_text S, class... A>
  void at_server(const io::ipv6_endpoint& server, const A&... args) noexcept {
    if (server.is_v4())
      lg_.template at<L, log::cat::ntp, S>(server.v4().address(), args...);
    else
      lg_.template at<L, log::cat::ntp, S>(server.address(), args...);
  }

  // A record in category ntp at L about the time before NTP's: `FromRtc` where that is always
  // the RTC's, else `Named`, the same text with the source's name as its first field.
  template <log::level L, log::message_text FromRtc, log::message_text Named, class... A>
  void about_source(const A&... args) noexcept {
    if constexpr (requires { Source::name(); })
      lg_.template at<L, log::cat::ntp, Named>(Source::name(), args...);
    else
      lg_.template at<L, log::cat::ntp, FromRtc>(args...);
  }

  // With Rtc, what the status line adds about the sources (ntp_marks): the system peer
  // last selected, and the last kiss, its sender and when it came (ntp_association sets
  // them). Without, empty.
  struct peer_state {
    io::ipv6_address server{};
    std::uint32_t kiss_code = 0; // 0: none yet
    io::ipv6_address kiss_from{};
    time::instant kiss_at{};
  };
  struct no_peer_state {};

  logger_type lg_;
  [[no_unique_address]] std::conditional_t<Rtc, peer_state, no_peer_state> peer_{};
  std::uint64_t requests_ = 0;        // request and request_failed add one each
  ntp_sync sync_{};                   // the last adjustment (`ago` unused); set by ntp_adjusted
  time::instant synced_at_{};         // when it was made; likewise
  std::optional<time::duration> utc_; // UTC minus the clock's instant; set by ntp_wall_time
};

} // namespace vtr::web_host
