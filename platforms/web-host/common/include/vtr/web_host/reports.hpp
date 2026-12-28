// How a host's parts report to the event log (decision 0108 item 24) without a dependency
// on `log`, chosen at compile time: a resolver, the NTP service, the HTTPS server and the
// mDNS responder each hold a `Reports` value, set by their host after its parts are built
// (`report_to`), and call it for each event:
//
//   op = lookup_started(name, type)             a lookup begins (decision 0244: an
//                                               operation; `op`, the token it returns, is
//                                               kept until its end, the next line); a
//                                               get's lookup adds its cause (dns_hook)
//   lookup_waiting(op, server, until)           the lookup waits for a server's answer
//                                               (lookup_waits.hpp; not through dns_hook)
//   answered(op, name, type, answer)            a lookup's answer (dns::result)
//   op = handshake_started(peer)                a TLS handshake begins
//   handshake(op, server_name, alpn)            a TLS handshake that completed
//   handshake_failed(op, has_alert, alert, from_peer)   one that did not
// An optional noexcept hook, handshake_error(errc, stopping, has_alert, alert, from_peer),
// records a failed handshake's public error code before connection cleanup. It is called
// on an exception or cancellation, and compiled out when Reports does not provide it.
//   ntp_adjusted(adjustment, offset_s, stratum) the NTP client's adjustment of its clock
//   ntp_wall_time(unix_ns)                      the clock's UTC just after it (when set)
//   ntp_association(event, server)              an association's state change or kiss
//   op = ntp_query_started(server)              an association's query sent (an operation)
//   ntp_replied(op, event)                      its reply taken (event: replied)
//   ntp_unanswered(op)                          the next query sent with no reply between
//   ntp_kissed(op, event, server)               a kiss-o'-death, the query's end when open
// The NTP service calls the four only with the event log, and holds the open queries.
//   ntp_pool(event, server)                     a pool source added or replaced
//   ntp_seeded(seed)                            the time from the RTC, or why none (rtc_seed.hpp)
//   ntp_rtc_time(unix_ns)                       the clock's UTC from the RTC (when seeded)
//   mdns_state(state, hostname)                 the mDNS responder's state change
//   claim = mdns_claim_started(hostname)        probing began: the claim of the name, an
//                                               operation held as its parts (operation_parts)
//   mdns_claim_step(claim, state)               announcing
//   mdns_probed(claim, round, rounds)           each probe sent
//   mdns_claim_waiting(claim, until)            the probe interval's timer after a probe
//   mdns_claimed(claim, hostname, renamed)      serving: the claim's end
//   mdns_claim_failed(claim, why)               probing again, or no address: its end
// The mDNS part's observer (mdns_reports.hpp) calls the six only with the event log.
//   mdns_addresses(change, hostname)            the addresses the responder advertises changed
//   ipv6_address(address, usable)               an IPv6 address became usable or went
//   ipv6_dns(server)                            DHCPv6 named a DNS server (web::ipv6)
//   link_local(change)                          the link-local address bound, lost to a
//                                               conflict, replaced by a lease or dropped
//                                               (web::link_local)
//
// `Reports` is `no_reports` in a host without web::event_log: empty, each call does nothing,
// so such a host compiles no report and holds no pointer. With the event log it is
// `events_reports<Events>`, a pointer to the log's events; `reports_for<Events>` picks one
// (Events void: none). Every call is noexcept and on the host's core.
//
// The one exception is the fetcher's resolver: `web::fetcher` is a type an application's
// handler names, so it cannot depend on the options, and its resolver reports through a
// `dns_hook` (a context and a function pointer, tested before each call) that the host sets
// when it has the event log. reported_resolver.hpp is the Linux and simulated hosts'
// resolver that reports; the UEFI host's lease_resolver reports itself.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>

namespace vtr::dns {
struct result; // <vtr/dns/resolver.hpp>
} // namespace vtr::dns

namespace vtr::web_host {

// An operation held as its parts across a seam (decision 0244): log::op_parts' values, the
// start as nanoseconds, so that this header, which every host includes with the event log
// or without, names no log type. event_log.hpp converts (host_events::parts_of, resumed).
struct operation_parts {
  std::uint32_t id = 0;     // 0: none open
  std::uint32_t parent = 0; // 0: none
  std::int64_t started_ns = 0;
};

// The operation a part keeps while it has no event log (decision 0244): nothing.
struct no_operation {
  [[nodiscard]] static constexpr bool open() noexcept { return false; }
  [[nodiscard]] static constexpr operation_parts release() noexcept { return {}; }
};

// An operation a part holds as a member, across its events, rather than in a frame (an NTP
// query, an mDNS claim): released without an end when the part goes, since the event log
// may go first, and an operation the program's end cut off has none.
template <class Op>
struct unended {
  Op op{};
  unended() = default;
  unended(unended&& other) noexcept : op(std::move(other.op)) {}
  unended& operator=(unended&&) = delete;
  ~unended() { (void)op.release(); }
};

// No event log: nothing reported, nothing held.
struct no_reports {
  template <class... Args>
  [[nodiscard]] static no_operation handshake_started(const Args&... /*unused*/) noexcept {
    return {};
  }
  template <class... Args>
  [[nodiscard]] static no_operation lookup_started(const Args&... /*unused*/) noexcept {
    return {};
  }
  template <class... Args>
  [[nodiscard]] static no_operation ntp_query_started(const Args&... /*unused*/) noexcept {
    return {};
  }
  template <class... Args>
  void answered(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void handshake(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void handshake_failed(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void ntp_adjusted(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void ntp_ensemble(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void ntp_wall_time(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void ntp_association(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void ntp_pool(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void ntp_seeded(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void ntp_rtc_time(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void mdns_state(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void mdns_addresses(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void ipv6_address(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void ipv6_dns(const Args&... /*unused*/) const noexcept {}
  template <class... Args>
  void link_local(const Args&... /*unused*/) const noexcept {}
};

// Each report passed to `Events` (the event log's host_events), which must outlive it.
template <class Events>
struct events_reports {
  Events* events = nullptr; // set by report_to before the host serves

  // An operation's start (decision 0244): the token it returns goes back with its end.
  template <class... Args>
  [[nodiscard]] auto handshake_started(const Args&... args) const noexcept {
    return events->handshake_started(args...);
  }
  template <class... Args>
  [[nodiscard]] auto lookup_started(const Args&... args) const noexcept {
    return events->lookup_started(args...);
  }
  template <class Op, class... Args>
  void lookup_waiting(Op& op, const Args&... args) const noexcept {
    events->lookup_waiting(op, args...);
  }
  template <class... Args>
  [[nodiscard]] auto ntp_query_started(const Args&... args) const noexcept {
    return events->ntp_query_started(args...);
  }
  template <class Op, class... Args>
  void ntp_replied(Op& op, const Args&... args) const noexcept {
    events->ntp_replied(op, args...);
  }
  template <class Op>
  void ntp_unanswered(Op& op) const noexcept {
    events->ntp_unanswered(op);
  }
  template <class Op, class... Args>
  void ntp_kissed(Op& op, const Args&... args) const noexcept {
    events->ntp_kissed(op, args...);
  }
  template <class... Args>
  [[nodiscard]] operation_parts mdns_claim_started(const Args&... args) const noexcept {
    return events->mdns_claim_started(args...);
  }
  template <class... Args>
  void mdns_claim_step(operation_parts& claim, const Args&... args) const noexcept {
    events->mdns_claim_step(claim, args...);
  }
  template <class... Args>
  void mdns_probed(operation_parts& claim, const Args&... args) const noexcept {
    events->mdns_probed(claim, args...);
  }
  template <class... Args>
  void mdns_claim_waiting(operation_parts& claim, const Args&... args) const noexcept {
    events->mdns_claim_waiting(claim, args...);
  }
  template <class... Args>
  void mdns_claimed(operation_parts& claim, const Args&... args) const noexcept {
    events->mdns_claimed(claim, args...);
  }
  template <class... Args>
  void mdns_claim_failed(operation_parts& claim, const Args&... args) const noexcept {
    events->mdns_claim_failed(claim, args...);
  }
  void mdns_claim_cancelled(operation_parts& claim) const noexcept {
    events->mdns_claim_cancelled(claim);
  }
  template <class Op, class... Args>
  void answered(Op& op, const Args&... args) const noexcept {
    events->answered(op, args...);
  }
  template <class Op, class... Args>
  void handshake(Op& op, const Args&... args) const noexcept {
    events->handshake(op, args...);
  }
  template <class Op, class... Args>
  void handshake_failed(Op& op, const Args&... args) const noexcept {
    events->handshake_failed(op, args...);
  }
  template <class... Args>
  void ntp_adjusted(const Args&... args) const noexcept {
    events->ntp_adjusted(args...);
  }
  template <class... Args>
  void ntp_ensemble(const Args&... args) const noexcept {
    events->ntp_ensemble(args...);
  }
  template <class... Args>
  void ntp_wall_time(const Args&... args) const noexcept {
    events->ntp_wall_time(args...);
  }
  template <class... Args>
  void ntp_association(const Args&... args) const noexcept {
    events->ntp_association(args...);
  }
  template <class... Args>
  void ntp_pool(const Args&... args) const noexcept {
    events->ntp_pool(args...);
  }
  template <class... Args>
  void ntp_seeded(const Args&... args) const noexcept {
    events->ntp_seeded(args...);
  }
  template <class... Args>
  void ntp_rtc_time(const Args&... args) const noexcept {
    events->ntp_rtc_time(args...);
  }
  template <class... Args>
  void mdns_state(const Args&... args) const noexcept {
    events->mdns_state(args...);
  }
  template <class... Args>
  void mdns_addresses(const Args&... args) const noexcept {
    events->mdns_addresses(args...);
  }
  template <class... Args>
  void ipv6_address(const Args&... args) const noexcept {
    events->ipv6_address(args...);
  }
  template <class... Args>
  void ipv6_dns(const Args&... args) const noexcept {
    events->ipv6_dns(args...);
  }
  template <class... Args>
  void link_local(const Args&... args) const noexcept {
    events->link_local(args...);
  }
};

// A web::fetch_status as a failed fetch's end names it, by its value: the order of
// libraries/net/web/include/vtr/web/fetch.hpp's fetch_status (change both).
template <class Status>
[[nodiscard]] constexpr std::string_view describe_fetch(Status status) noexcept {
  constexpr std::string_view names[] = {"ok",
                                        "name not found",
                                        "resolver timed out",
                                        "resolver failed",
                                        "connect failed",
                                        "bad response",
                                        "too large",
                                        "timed out",
                                        "no resources",
                                        "canceled",
                                        "invalid request"};
  const auto at = static_cast<std::size_t>(status);
  return at < sizeof names / sizeof names[0] ? names[at] : std::string_view("unknown");
}

// The fetcher's report to `events` (a host_events, which must outlive every get): `Hook` is
// web::fetch_hook (<vtr/web/fetch.hpp>, which the hosts that fetch include), a template
// argument so this header does not include it. Each get is an operation under its cause
// (decision 0244 item 12).
template <class Hook, class Events>
[[nodiscard]] Hook fetch_hook_to(Events& events) noexcept {
  using trace_type = decltype(Hook{}.started(nullptr, {}, nullptr, 0, {}));
  Hook hook{};
  hook.context = &events;
  hook.started = [](void* self, auto parent, const char* host, std::uint16_t port,
                    auto target) noexcept {
    return static_cast<Events*>(self)->template fetch_started<trace_type>(parent.id, host, port,
                                                                          target);
  };
  hook.stepped = [](void* self, auto& trace, auto /*step*/) noexcept {
    static_cast<Events*>(self)->fetch_connected(trace);
  };
  hook.ended = [](void* self, auto& trace, const auto* got) noexcept {
    static_cast<Events*>(self)->fetch_ended(trace, got);
  };
  hook.connect_waiting = [](void* self, auto& trace, auto until) noexcept {
    fetch_connect_waiting(*static_cast<Events*>(self), trace, until); // tcp_waits.hpp
  };
  return hook;
}

// The reports of a host whose event log's events are `Events` (void: no event log).
template <class Events>
using reports_for = std::conditional_t<std::is_void_v<Events>, no_reports, events_reports<Events>>;

// Whether `Reports` reports anything (a host with the event log).
template <class Reports>
inline constexpr bool reports_anything = !std::is_same_v<Reports, no_reports>;
// Whether `Reports` reaches an event log's events (events_reports): what follows a
// connection (delivery.hpp) or an HTTP/3 handshake needs, which a Reports of handshake
// hooks alone (a host's diagnostics) does not give.
template <class Reports>
inline constexpr bool reports_events = requires(const Reports& reports) { reports.events; };
// The type of `Reports`' events pointer (reports_events), or void* for a Reports without one,
// so that a type naming it builds for every Reports.
template <class Reports>
struct reports_events_of {
  using type = void*;
};
// A Reports with events: their pointer's own type.
template <class Reports>
  requires reports_events<Reports>
struct reports_events_of<Reports> {
  using type = decltype(std::declval<Reports&>().events);
};

// The fetcher's resolver's report (the header comment): unset, nothing is reported.
// A lookup's operation crosses it as the token's parts (operation_parts), which the lookup
// keeps from lookup_started to answered. A lookup a get asks for carries the get's
// operation (`parent`, a web::cause the connector passed on: dns::connector's context), the
// lookup's parent in the log; one without has parent 0, no parent.
struct dns_hook {
  void* context = nullptr;
  operation_parts (*started_fn)(void* context, const char* name, std::uint16_t type,
                                std::uint32_t parent) noexcept = nullptr;
  void (*answered_fn)(void* context, const operation_parts& op, const char* name,
                      std::uint16_t type, const dns::result& answer) noexcept = nullptr;

  [[nodiscard]] operation_parts lookup_started(const char* name,
                                               std::uint16_t type) const noexcept {
    return started_fn != nullptr ? started_fn(context, name, type, 0) : operation_parts{};
  }
  // `Cause` is web::cause (a template, so this header does not include web's).
  template <class Cause>
  [[nodiscard]] operation_parts lookup_started(const char* name, std::uint16_t type,
                                               Cause parent) const noexcept {
    return started_fn != nullptr ? started_fn(context, name, type, parent.id) : operation_parts{};
  }
  void answered(const operation_parts& op, const char* name, std::uint16_t type,
                const dns::result& answer) const noexcept {
    if (answered_fn != nullptr)
      answered_fn(context, op, name, type, answer);
  }

  // The hook to `events` (a host_events), which must outlive every lookup.
  template <class Events>
  static dns_hook to(Events& events) noexcept {
    return {&events,
            [](void* self, const char* name, std::uint16_t type, std::uint32_t parent) noexcept {
              return static_cast<Events*>(self)->lookup_parts(name, type, parent);
            },
            [](void* self, const operation_parts& op, const char* name, std::uint16_t type,
               const dns::result& answer) noexcept {
              static_cast<Events*>(self)->answered_parts(op, name, type, answer);
            }};
  }
};

} // namespace vtr::web_host
