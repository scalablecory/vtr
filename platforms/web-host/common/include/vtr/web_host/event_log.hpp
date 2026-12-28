// The event log a web host keeps for an application that asks for it (decision 0108 items
// 24 and 25): the option `web::event_log` (or `web::event_log_at<level>` for another
// minimum level), and `host_events`, the logger every host builds over its own sinks with
// one function per event its seams report. Work that takes time is an operation (decision
// 0244: a start, its progress, one end, tied by an id), made by a `..._started` call whose
// token (or its parts, log::op_parts, across an erased seam) the caller keeps until the end:
//
//   dhcp  dhcp_state(lease, from, to, addr)      the UEFI client's exchange (an operation)
//         address(lease, addr, dns),             its end: the lease bound or given up (a
//         address_lost(lease)                    line of its own with no exchange open)
//         ipv6_dns(server)                       a DNS server from DHCPv6 (web::ipv6)
//   net   link(up)                               the UEFI host's carrier changes
//         ipv6_address(addr, usable)             an IPv6 address usable or gone (web::ipv6)
//         link_local(change)                     the IPv4 link-local address bound, lost
//                                                to a conflict, replaced by a lease or
//                                                dropped (web::link_local)
//   dns   lookup_started(name, type),            each lookup, from the resolvers
//         lookup_waiting(op, server, until),     each wait for a server's answer
//         answered(op, name, type, answer)
//   http  request_started(head, peer),           each request, through logged_handler
//         request(op, head, peer, status),       (request_log.hpp); a throw is an error
//         request_failed(op, head, peer)
//         fetch_started, fetch_connected,        each upstream fetch, under its request
//         fetch_ended                            (web::fetcher's hook: reports.hpp)
//   tls   handshake_started(peer),               each HTTPS handshake, from https_server
//         handshake(op, name, alpn),
//         handshake_failed(op, has_alert, alert, from_peer)
//         quic_handshake_started(peer)           each HTTP/3 one, its end the same (h3_handshakes)
//   ntp  ntp_adjusted(adjustment, offset, stratum)   the NTP service's (web::ntp) clock
//         ntp_query_started(server),             each query, from its send to its reply,
//         ntp_replied(op, event),                kiss or none (the service holds one per
//         ntp_unanswered(op), ntp_kissed(...)    association)
//         ntp_association(event, server)         a state change, or a kiss with no query
//         ntp_ensemble(refined, count, offset, frequency) acquisition and later refinement
//         ntp_pool(replaced, server, why)        a source added from the pool or replaced
//         ntp_seeded(seed)                       the time from the RTC, or why none
//         ntp_rtc_time(unix_ns)                  (no line) lines and status show it, "~"
//         ntp_wall_time(unix_ns)                 (no line) lines and status show UTC from now
//   mdns  mdns_claim_started(hostname), ...      the claim of a name (an operation): its
//                                                probes, announcing, serving (mdns_reports)
//         mdns_state(state, hostname, wanted)    waiting for an address, a renamed probe
//         mdns_addresses(change, hostname)       the addresses it advertises changed (the
//                                                cause)
//   boot  (the UEFI host's part with             the boot's steps, each at the instant it
//         web::zoned_display, host_log.hpp)      happened (log::logger::aside_at): the
//                                                platform ready, the NIC, the listeners,
//                                                the first address, the clock synchronized.
//                                                Asides: on /log and the display, no line on
//                                                the console (which printed those steps
//                                                itself); one record each per boot, none
//                                                per request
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

#include <array>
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
#include <vtr/web_host/delivery.hpp>
#include <vtr/web_host/event_log_option.hpp> // IWYU pragma: export
#include <vtr/web_host/event_text.hpp>
#include <vtr/web_host/link_local_option.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/reports.hpp>
#include <vtr/web_host/request_line.hpp>
#include <vtr/web_host/rtc_seed.hpp>
#include <vtr/web_host/status_line.hpp>

namespace vtr::web_host {

static_assert(held_request::text_capacity == log::text_capacity,
              "delivery.hpp's held text holds a record's");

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
  using logger_type = log::logger<event_config<Option::min_level, Option::level_slots>, Sinks>;

  // `clock` stamps the records and times the requests; it must outlive this.
  host_events(time::clock_ref clock, Sinks sinks) noexcept : lg_(clock, std::move(sinks)) {}
  // With run-time levels (Option::level_slots above 0), each category's starting level as
  // `option` gives it (event_log_at::with): the host calls it once, as it builds its log.
  void start_levels(const Option& option) noexcept {
    if constexpr (Option::level_slots > 0) {
      constexpr std::uint8_t floor = static_cast<std::uint8_t>(
          Option::min_level > log::level::info ? Option::min_level : log::level::info);
      for (std::size_t id = 0; id < Option::level_slots; ++id) {
        const std::uint8_t at = option.start.at[id];
        const log::category slot{static_cast<std::uint16_t>(id), "", 0};
        (void)lg_.set_level(slot, static_cast<log::level>(at == 0xff ? floor : at));
      }
    } else {
      (void)option;
    }
  }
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

  // A lease's exchange is an operation (decision 0244), which the UEFI host's event-log part
  // holds as its parts (`lease`, id 0 while none is open) from the DHCP client's state changes
  // (`State`: dhcp::state, a template so this header does not include dhcp): "lease" from
  // selecting, "renew {addr}" from renewing, "confirm {addr}" from rebooting; a progress at
  // each later state ("offer of {addr}", "check {addr}", "rebinding"); done with the address
  // when it is bound (address, below: the line it would be without the operation), failed
  // when the client starts over or the address is given up.
  using lease_op = log::operation<logger_type, log::level::info, log::cat::dhcp>;
  template <class State>
  void dhcp_state(log::op_parts& lease, State from, State to, io::ipv4_address addr) noexcept {
    lease_op op = lg_.template resume<log::level::info, log::cat::dhcp>(lease);
    switch (to) {
    case State::selecting:
      op.template failed<"started over">();
      op = lg_.template start<log::cat::dhcp, "lease">();
      break;
    case State::renewing:
      op.template failed<"started over">();
      op = lg_.template start<log::cat::dhcp, "renew {addr}">(addr);
      break;
    case State::rebooting:
      op.template failed<"started over">();
      op = lg_.template start<log::cat::dhcp, "confirm {addr}">(addr);
      break;
    case State::requesting:
      op.template progress<"offer of {addr}">(addr);
      break;
    case State::probing:
      op.template progress<"check {addr}">(addr);
      break;
    case State::rebinding:
      op.template progress<"rebinding">();
      break;
    case State::init:
      if (from != State::bound) // a bound lease's loss is address_lost's end
        op.template failed<"started over">();
      break;
    case State::bound:
      break; // address ended it, with the address
    }
    lease = op.release();
  }
  // The lease's address, as the end of its exchange when one is open, else a line of its own.
  void address(log::op_parts& lease, io::ipv4_address addr, io::ipv4_address dns_server) noexcept {
    lease_op op = lg_.template resume<log::level::info, log::cat::dhcp>(lease);
    lease = {};
    if (op.open())
      op.template done<"address {addr}, DNS server {dns}">(addr, dns_server);
    else
      address(addr, dns_server);
  }
  void address_lost(log::op_parts& lease) noexcept {
    lease_op op = lg_.template resume<log::level::info, log::cat::dhcp>(lease);
    lease = {};
    if (op.open())
      op.template failed<"address given up">();
    else
      address_lost();
  }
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

  // A lookup is an operation (decision 0244): "{type} {name}", ended by the first address
  // ("{type} {name} → {addr}", each further one a line "{name} → {addr}"), or why there is
  // none: done for no data (an IPv6-only name's A, an IPv4-only name's AAAA), failed for
  // anything else. The end repeats the start: the zoned display shows what it adds.
  using lookup_op = log::operation<logger_type, log::level::info, log::cat::dns>;
  [[nodiscard]] lookup_op lookup_started(const char* name, std::uint16_t type) noexcept {
    return lg_.template start<log::cat::dns, "{type} {name}">(type_text(type), name);
  }
  void answered(lookup_op& op, const char* name, std::uint16_t type,
                const dns::result& answer) noexcept {
    const std::string_view asked = name != nullptr ? std::string_view(name) : std::string_view();
    const std::string_view kind = type_text(type);
    if (answer.code == dns::status::ok && answer.count > 0 && type == dns::type_a) {
      op.template done<"{type} {name} → {addr}">(kind, asked, answer.v4(0));
      for (std::size_t i = 1; i < answer.count; ++i)
        lg_.template info<log::cat::dns, "{name} → {addr}">(asked, answer.v4(i));
    } else if (answer.code == dns::status::ok && answer.count > 0 && type == dns::type_aaaa) {
      op.template done<"{type} {name} → {addr}">(kind, asked, answer.v6(0));
      for (std::size_t i = 1; i < answer.count; ++i)
        lg_.template info<log::cat::dns, "{name} → {addr}">(asked, answer.v6(i));
    } else if (answer.code == dns::status::no_data) {
      op.template done<"{type} {name}: {answer}">(kind, asked, lookup_text(answer.code));
    } else {
      op.template failed<"{type} {name}: {answer}">(kind, asked, lookup_text(answer.code));
    }
  }
  // The lookup's wait for `server`'s answer until `until`, the resolver's deadline for it
  // (decision 0244 amendment A4: lookup_waits.hpp; a mapped IPv4 address as IPv4); the
  // executor's clock is the logger's.
  template <class Address>
  void lookup_waiting(lookup_op& op, const Address& server, time::instant until) noexcept {
    if constexpr (std::is_same_v<Address, io::ipv6_address>)
      if (server.is_v4_mapped()) {
        op.template wait<"answer from {server}">(until, server.v4());
        return;
      }
    op.template wait<"answer from {server}">(until, server);
  }
  // The same through a seam that holds the token's parts (dns_hook: reports.hpp, a fetcher's
  // resolver), the child of `parent`: the operation of the get that asked for it, which its
  // connector passes to the resolver (dns::connector's context), 0 for none.
  [[nodiscard]] operation_parts lookup_parts(const char* name, std::uint16_t type,
                                             std::uint32_t parent_id) noexcept {
    const log::op_id parent{parent_id};
    return parts_of(
        lg_.template start<log::cat::dns, "{type} {name}">(parent, type_text(type), name));
  }
  void answered_parts(const operation_parts& parts, const char* name, std::uint16_t type,
                      const dns::result& answer) noexcept {
    lookup_op op = resumed<log::cat::dns>(parts);
    answered(op, name, type, answer);
  }
  // An operation's token as the parts a seam holds (reports.hpp), and back.
  template <class Op>
  [[nodiscard]] static operation_parts parts_of(Op&& op) noexcept {
    const log::op_parts parts = op.release();
    return {.id = parts.id, .parent = parts.parent, .started_ns = parts.started.ns};
  }
  template <log::category C>
  [[nodiscard]] log::operation<logger_type, log::level::info, C>
  resumed(const operation_parts& parts) noexcept {
    return lg_.template resume<log::level::info, C>(log::op_parts{
        .id = parts.id, .parent = parts.parent, .started = time::instant{parts.started_ns}});
  }
  // An upstream fetch (web::basic_fetcher's get, through its fetch_hook: reports.hpp) is an
  // operation under the request whose handler gave its web::cause: "GET {host}{target}"
  // (the port after the host when it is not 80), "connected", then done with the upstream's
  // status (notice from 400) or failed with why the get gave none. `Trace` is
  // web::fetch_trace, `Got` web::fetched: templates, so this header does not include the
  // fetcher's.
  template <class Trace>
  [[nodiscard]] Trace fetch_started(std::uint32_t parent, const char* host, std::uint16_t port,
                                    std::string_view target) noexcept {
    const std::string_view name = host != nullptr ? std::string_view(host) : std::string_view();
    const log::op_id cause{parent};
    log::op_parts parts{};
    if (port == 80)
      parts =
          lg_.template start<log::cat::http, "GET {host}{target}">(cause, name, target).release();
    else
      parts =
          lg_.template start<log::cat::http, "GET {host}:{port}{target}">(cause, name, port, target)
              .release();
    return Trace{.id = parts.id, .parent = parts.parent, .started_ns = parts.started.ns};
  }
  template <class Trace>
  void fetch_connected(Trace& trace) noexcept {
    fetch_op op = resume_fetch(trace);
    op.template progress<"connected">();
    const log::op_parts parts = op.release();
    trace.id = parts.id;
  }
  template <class Trace, class Got>
  void fetch_ended(Trace& trace, const Got* got) noexcept {
    fetch_op op = resume_fetch(trace);
    trace.id = 0;
    if (got == nullptr)
      op.template failed<log::level::error, "threw">();
    else if (got->status != decltype(got->status){}) // fetch_status::ok is its first value
      op.template failed<"{why}">(describe_fetch(got->status));
    else if (got->code >= 400)
      op.template done<log::level::notice, "{status}">(got->code);
    else
      op.template done<"{status}">(got->code);
  }

  using fetch_op = log::operation<logger_type, log::level::info, log::cat::http>;
  template <class Trace>
  fetch_op resume_fetch(const Trace& trace) noexcept {
    return lg_.template resume<log::level::info, log::cat::http>(log::op_parts{
        .id = trace.id, .parent = trace.parent, .started = time::instant{trace.started_ns}});
  }

  // A query type as a lookup's start names it.
  [[nodiscard]] static constexpr std::string_view type_text(std::uint16_t type) noexcept {
    return type == dns::type_a ? "A" : (type == dns::type_aaaa ? "AAAA" : "?");
  }

  // A request is an operation (decision 0244): its start names the peer (a mapped IPv4 address as
  // IPv4), the method, the target and the version, and its end repeats them with the status, so the
  // end alone is the whole request line; both fitted to the console (request_line.hpp). HTTP/1.1 on
  // the HTTPS port is "HTTP/1.1 TLS" (version_shown). The end is done for 1xx to 3xx (info) and 4xx
  // (notice), failed for 5xx (warning) and for a throw (error, "threw: 500"). The console adds the
  // elapsed time. On a connection the events follow (`conn`, delivery.hpp), a request is its child,
  // and its end waits until its response's last byte is sent when the transport tells it, the same
  // end as above (request_delivered), its elapsed time the sent response's; a response that waits
  // to be sent adds a progress record, "sending" and the status (request_sending). A host whose
  // receive loop reports to the deliveries (deliveries::listen_to) adds one more after the end
  // when the peer acknowledges the response's last byte, "acked at" its time since the
  // request's start (request_acked).
  using request_op = log::operation<logger_type, log::level::info, log::cat::http>;
  [[nodiscard]] request_op request_started(const http::request_head& head,
                                           const io::ipv6_address& peer,
                                           connection_watch* conn = nullptr) noexcept {
    request_op op;
    const log::op_id parent{conn != nullptr ? conn->op.id : 0};
    if (conn != nullptr)
      ++conn->requests;
    fitted_request(head, peer, conn, 0,
                   [&](const auto& who, std::string_view method, std::string_view target,
                       std::string_view version) {
                     op = lg_.template start<log::cat::http, "{peer} {method} {target} {version}">(
                         parent, who, method, target, version);
                   });
    return op;
  }
  void request(request_op& op, const http::request_head& head, const io::ipv6_address& peer,
               std::uint16_t status, connection_watch* conn = nullptr,
               std::uint32_t stream = 0) noexcept {
    if (conn != nullptr && conn->holds() && op.open()) {
      if (held_request* held = deliveries_.hold(*conn, stream)) {
        fitted_request(head, peer, conn, request_status_columns,
                       [&](const auto&, std::string_view method, std::string_view target,
                           std::string_view version) { held->keep(method, target, version); });
        held->peer = peer;
        held->status = status;
        held->op = parts_of(std::move(op));
        return;
      }
    }
    ++requests_;
    fitted_request(
        head, peer, conn, request_status_columns,
        [&](const auto& who, std::string_view method, std::string_view target,
            std::string_view version) { request_end(op, who, method, target, version, status); });
    connection_status(conn, head.version_text());
  }
  // A connection's line after each of its requests ends: its version and requests so far, a
  // status (decision 0244 amendment A2: shown on the display, not the console or /log). The
  // line's label says HTTPS, so `version`, as version_shown has it, goes without its " TLS".
  void connection_status(connection_watch* conn, std::string_view version) noexcept {
    if (conn == nullptr || conn->op.id == 0)
      return;
    auto op = resumed<log::cat::net>(conn->op);
    op.template status<"{version} · {n} {noun}">(version.substr(0, version.find(' ')),
                                                 conn->requests, requests_noun(conn->requests));
    conn->op = parts_of(std::move(op));
  }
  // `conn`'s HTTP/1.1 response written whole, or its HTTP/2 stream `stream`'s; then a held
  // one written, not all sent (deliveries).
  void response_written(connection_watch& conn) noexcept { deliveries_.written(conn); }
  void response_written(connection_watch& conn, std::uint32_t stream) noexcept {
    deliveries_.written(conn, stream);
  }
  void request_sending(held_request& held) noexcept {
    request_op op = resumed<log::cat::http>(held.op);
    op.template progress<"sending {status}">(held.status);
    held.op = parts_of(std::move(op));
  }
  // Then what it waits on in the transport (deliveries::say_sending): tcp_waits.hpp.
  void request_send_waiting(held_request& held, const send_wait& wait) noexcept {
    send_waiting(*this, held, wait);
  }
  // HTTP/2 stream `stream`'s response waits for window (logged_handler): h2_waits.hpp.
  template <class Wait>
  void window_waiting(connection_watch& conn, std::uint32_t stream, const Wait& wait) noexcept {
    h2_window_waiting(*this, conn, stream, wait);
  }
  // A held request's end (deliveries, once its response is sent or its connection closed).
  void request_delivered(const held_request& held, connection_watch& conn) noexcept {
    ++requests_;
    request_op op = resumed<log::cat::http>(held.op);
    if (held.peer.is_v4_mapped())
      request_end(op, held.peer.v4(), held.method(), held.target_text(), held.version(),
                  held.status);
    else
      request_end(op, held.peer, held.method(), held.target_text(), held.version(), held.status);
    connection_status(&conn, held.version());
  }
  // A step of a live request (logged_handler): a quiet status (decision 0244 A2), its line's
  // state on the display, which the console and /log leave out. `Step` is request_log.hpp's
  // request_step (a template here, so this header does not include the handler's).
  template <class Step>
  void request_step(request_op& op, Step step) noexcept {
    if (step == Step::reading_body)
      op.template status<"reading body">();
    else
      op.template status<"streaming">();
  }
  // A sent request's acknowledgment (deliveries, with an input tap): a progress after its
  // end, "acked at" the time since the request's start: an aside (log::site::aside), which
  // /log and the display show and the console leaves out (hello-web's log.js too, by these
  // words: change both). Its parts stay ended.
  void request_acked(const held_request& held) noexcept {
    request_op op = resumed<log::cat::http>(held.op);
    op.template aside<"acked at {elapsed}">(lg_.clock().now() - time::instant{held.op.started_ns});
    (void)op.release();
  }
  void request_failed(request_op& op, const http::request_head& head, const io::ipv6_address& peer,
                      const connection_watch* conn = nullptr) noexcept {
    ++requests_;
    fitted_request(
        head, peer, conn, request_threw_columns,
        [&](const auto& who, std::string_view method, std::string_view target,
            std::string_view version) {
          op.template failed<log::level::error, "{peer} {method} {target} {version} threw: 500">(
              who, method, target, version);
        });
  }

  // A handshake is an operation (decision 0244), from the client's first byte (the peer, a
  // mapped IPv4 address as IPv4) to its end: done with its ALPN, failed with the alert.
  // `server_name` is tls::server's: the configured name the client asked for, always empty
  // on the hosts, whose servers configure none (they serve any name), so it is not shown;
  // the name the client sent is not kept past its ClientHello.
  using handshake_op = log::operation<logger_type, log::level::info, log::cat::tls>;
  [[nodiscard]] handshake_op handshake_started(const io::ipv6_address& peer,
                                               const connection_watch* conn = nullptr) noexcept {
    const log::op_id parent{conn != nullptr ? conn->op.id : 0};
    if (peer.is_v4_mapped())
      return lg_.template start<log::cat::tls, "handshake from {peer}">(parent, peer.v4());
    return lg_.template start<log::cat::tls, "handshake from {peer}">(parent, peer);
  }
  // An HTTP/3 connection's handshake (h3_handshakes.hpp), under its connection's operation
  // when it has one, ended as a TLS one is.
  [[nodiscard]] handshake_op
  quic_handshake_started(const io::ipv6_address& peer,
                         const connection_watch* conn = nullptr) noexcept {
    const log::op_id parent{conn != nullptr ? conn->op.id : 0};
    if (peer.is_v4_mapped())
      return lg_.template start<log::cat::tls, "QUIC handshake from {peer}">(parent, peer.v4());
    return lg_.template start<log::cat::tls, "QUIC handshake from {peer}">(parent, peer);
  }

  // A server connection is an operation in category net (delivery.hpp; its requests, its
  // children, are http's, which counts them as served), from its accept (`secure`: on the
  // HTTPS port) to its close, whose end counts its requests; held request ends end with it.
  // Its label is short ("HTTP client 10.0.0.4") so a half-width zone shows it whole.
  void connection_started(connection_watch& conn, const io::ipv6_address& peer,
                          bool secure) noexcept {
    log::operation<logger_type, log::level::info, log::cat::net> op;
    const std::string_view port = secure ? std::string_view("HTTPS") : std::string_view("HTTP");
    if (peer.is_v4_mapped())
      op = lg_.template start<log::cat::net, "{port} client {peer}">(port, peer.v4());
    else
      op = lg_.template start<log::cat::net, "{port} client {peer}">(port, peer);
    conn.op = parts_of(std::move(op));
    conn.secure = secure;
  }
  // An HTTP/3 connection (h3_handshakes.hpp), from its first Initial to its close: as a TCP
  // one, "QUIC client 10.0.0.4", ended by connection_ended. `conn` is its slot's, which
  // follows the slot's connections in turn: its count starts again.
  void quic_connection_started(connection_watch& conn, const io::ipv6_address& peer) noexcept {
    conn.requests = 0;
    log::operation<logger_type, log::level::info, log::cat::net> op;
    if (peer.is_v4_mapped())
      op = lg_.template start<log::cat::net, "QUIC client {peer}">(peer.v4());
    else
      op = lg_.template start<log::cat::net, "QUIC client {peer}">(peer);
    conn.op = parts_of(std::move(op));
  }
  void connection_ended(connection_watch& conn) noexcept {
    deliveries_.closed(conn);
    auto op = resumed<log::cat::net>(conn.op);
    conn.op = {};
    op.template done<"closed after {n} {noun}">(conn.requests, requests_noun(conn.requests));
  }
  // The ends held until their responses are sent (delivery.hpp).
  [[nodiscard]] web_host::deliveries<host_events>& deliveries() noexcept { return deliveries_; }
  void handshake(handshake_op& op, std::string_view /*server_name*/,
                 std::string_view alpn) noexcept {
    op.template done<"handshake, ALPN {alpn}">(alpn.empty() ? std::string_view("(none)") : alpn);
  }
  void handshake_failed(handshake_op& op, bool has_alert, std::uint8_t alert,
                        bool from_peer) noexcept {
    if (!has_alert)
      op.template failed<"handshake failed without an alert">();
    else if (from_peer)
      op.template failed<"handshake failed: the client's alert {alert}">(alert);
    else
      op.template failed<"handshake failed: alert {alert} sent">(alert);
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
    lg_.template info<log::cat::ntp, // a half-width zone's line; ppb: the frequency's unit
                      "ensemble {phase}: {sources} sources, offset {offset}, {frequency} ppb">(
        refined ? std::string_view("refined") : std::string_view("acquired"), sources,
        time::duration{static_cast<std::int64_t>(offset_s * 1e9)},
        static_cast<std::int64_t>(frequency * 1e9));
  }
  // A query is an operation (decision 0244), from its send ("query {server}") to the reply
  // (done with the server's filtered offset), a kiss (failed with its code), or the
  // association's next query with none between (failed: no reply). The NTP service holds
  // each association's open query (ntp_service.hpp). No delay, so a half-width zone's state
  // holds it: the elapsed time is the round trip, and /ntp has the filtered delay.
  using query_op = log::operation<logger_type, log::level::info, log::cat::ntp>;
  [[nodiscard]] query_op ntp_query_started(const io::ipv6_endpoint& server) noexcept {
    if (server.is_v4())
      return lg_.template start<log::cat::ntp, "query {server}">(server.v4().address());
    return lg_.template start<log::cat::ntp, "query {server}">(server.address());
  }
  void ntp_replied(query_op& op, const ntp::association_event& event) noexcept {
    if (event.has_sample)
      op.template done<"offset {offset}">(
          time::duration{static_cast<std::int64_t>(event.offset * 1e9)});
    else
      op.template done<"replied">();
  }
  void ntp_unanswered(query_op& op) noexcept { op.template failed<"no reply">(); }
  // A kiss-o'-death (RFC 5905 7.4): the end of `op` when it is open, else a line of its own.
  void ntp_kissed(query_op& op, const ntp::association_event& event,
                  const io::ipv6_endpoint& server) noexcept {
    const std::uint32_t kiss = event.kiss_code;
    if constexpr (Rtc) {
      peer_.kiss_code = kiss;
      peer_.kiss_from = server.address();
      peer_.kiss_at = now();
    }
    const char code[4] = {static_cast<char>(kiss >> 24), static_cast<char>(kiss >> 16),
                          static_cast<char>(kiss >> 8), static_cast<char>(kiss)};
    const std::string_view text(code, sizeof code);
    if (op.open()) {
      if (server.is_v4())
        op.template failed<log::level::warning, "{server} sent the kiss {code}">(
            server.v4().address(), text);
      else
        op.template failed<log::level::warning, "{server} sent the kiss {code}">(server.address(),
                                                                                 text);
      return;
    }
    at_server<log::level::warning, "{server} sent the kiss {code}">(server, text);
  }

  // A state change, or a kiss with no open query (ntp_kissed), or a send with no query to
  // open (a line of its own).
  void ntp_association(const ntp::association_event& event,
                       const io::ipv6_endpoint& server) noexcept {
    if (event.what == ntp::association_event::kind::queried) {
      at_server<log::level::info, "{server} queried">(server);
      return;
    }
    if (event.what == ntp::association_event::kind::replied)
      return; // the end of a query (ntp_replied)
    if (event.what == ntp::association_event::kind::kiss) {
      query_op none;
      ntp_kissed(none, event, server);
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

  // The claim of an mDNS name, an operation (decision 0244) the mDNS part's observer holds
  // as its parts (mdns_reports.hpp): "claim {name}.local" when probing begins, a progress
  // per probe sent and at announcing, done at serving ("{name}.local serving", a warning
  // when a conflict renamed it), failed when it loses its address, cancelled when it probes
  // again.
  using claim_op = log::operation<logger_type, log::level::info, log::cat::mdns>;
  [[nodiscard]] operation_parts mdns_claim_started(std::string_view hostname) noexcept {
    return parts_of(lg_.template start<log::cat::mdns, "claim {name}.local">(hostname));
  }
  void mdns_claim_step(operation_parts& claim, std::string_view state) noexcept {
    claim_op op = resumed<log::cat::mdns>(claim);
    op.template progress<"{state}">(state);
    claim = parts_of(op);
  }
  void mdns_probed(operation_parts& claim, unsigned round, unsigned rounds) noexcept {
    claim_op op = resumed<log::cat::mdns>(claim);
    op.template progress<"probe {round} of {rounds}">(round, rounds);
    claim = parts_of(op);
  }
  // The claim's wait for the probe interval's timer until `until` (mdns::responder's observer
  // `waiting`; its Timers are the executor, whose clock the logger reads).
  void mdns_claim_waiting(operation_parts& claim, time::instant until) noexcept {
    claim_op op = resumed<log::cat::mdns>(claim);
    op.template wait<"timer">(until);
    claim = parts_of(op);
  }
  void mdns_claimed(operation_parts& claim, std::string_view hostname, bool renamed) noexcept {
    claim_op op = resumed<log::cat::mdns>(claim);
    claim = {};
    if (renamed)
      op.template done<log::level::warning, "{name}.local serving: the name asked for was taken">(
          hostname);
    else
      op.template done<"{name}.local serving">(hostname);
  }
  void mdns_claim_failed(operation_parts& claim, std::string_view why) noexcept {
    claim_op op = resumed<log::cat::mdns>(claim);
    claim = {};
    op.template failed<"{why}">(why);
  }
  // A claim another took the place of (an address change probes the name again): cancelled,
  // not failed, since nothing went wrong.
  void mdns_claim_cancelled(operation_parts& claim) noexcept {
    claim_op op = resumed<log::cat::mdns>(claim);
    claim = {};
    op.cancel();
  }

  // `state`: what the responder does now ("probing", "announcing", ...) for `hostname`;
  // `renamed`: a conflict made it other than the name asked for. With the claim operation,
  // the mDNS part reports only waiting for an address, and a renamed probing, here.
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

private:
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
  // The version as a request's line names it: HTTP/1.x on the HTTPS port says TLS, so it
  // reads apart from the plaintext one (HTTP/2 and HTTP/3 are served over TLS alone).
  [[nodiscard]] static std::string_view version_shown(const http::request_head& head,
                                                      const connection_watch* conn) noexcept {
    if (conn == nullptr || !conn->secure || head.version_major != 1)
      return head.version_text();
    return head.version_minor == 0 ? "HTTP/1.0 TLS" : "HTTP/1.1 TLS";
  }
  // A request's fields fitted to the console (request_line.hpp's fitted_request).
  template <class Emit>
  static void fitted_request(const http::request_head& head, const io::ipv6_address& peer,
                             const connection_watch* conn, std::size_t outcome_columns,
                             const Emit& emit) noexcept {
    web_host::fitted_request(head.method, head.target, version_shown(head, conn), peer,
                             outcome_columns, emit);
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
  web_host::deliveries<host_events> deliveries_{*this}; // request ends held for delivery
};

} // namespace vtr::web_host

#include <vtr/web_host/h2_waits.hpp>  // IWYU pragma: export
#include <vtr/web_host/tcp_waits.hpp> // IWYU pragma: export
#include <vtr/web_host/tls_waits.hpp> // IWYU pragma: export
