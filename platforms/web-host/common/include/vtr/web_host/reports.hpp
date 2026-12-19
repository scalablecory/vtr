// How a host's parts report to the event log (decision 0108 item 24) without a dependency
// on `log`, chosen at compile time: a resolver, the NTP service, the HTTPS server and the
// mDNS responder each hold a `Reports` value, set by their host after its parts are built
// (`report_to`), and call it for each event:
//
//   answered(name, type, answer)                a lookup's answer (dns::result)
//   handshake(server_name, alpn)                a TLS handshake that completed
//   handshake_failed(has_alert, alert, from_peer)   one that did not
// An optional noexcept hook, handshake_error(errc, stopping, has_alert, alert, from_peer),
// records a failed handshake's public error code before connection cleanup. It is called
// on an exception or cancellation, and compiled out when Reports does not provide it.
//   ntp_adjusted(adjustment, offset_s, stratum) the NTP client's adjustment of its clock
//   ntp_wall_time(unix_ns)                      the clock's UTC just after it (when set)
//   ntp_association(event, server)              an association's state change or kiss
//   ntp_pool(event, server)                     a pool source added or replaced
//   ntp_seeded(seed)                            the time from the RTC, or why none (rtc_seed.hpp)
//   ntp_rtc_time(unix_ns)                       the clock's UTC from the RTC (when seeded)
//   mdns_state(state, hostname)                 the mDNS responder's state change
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

#include <cstdint>
#include <type_traits>

namespace vtr::dns {
struct result; // <vtr/dns/resolver.hpp>
} // namespace vtr::dns

namespace vtr::web_host {

// No event log: nothing reported, nothing held.
struct no_reports {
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

  template <class... Args>
  void answered(const Args&... args) const noexcept {
    events->answered(args...);
  }
  template <class... Args>
  void handshake(const Args&... args) const noexcept {
    events->handshake(args...);
  }
  template <class... Args>
  void handshake_failed(const Args&... args) const noexcept {
    events->handshake_failed(args...);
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

// The reports of a host whose event log's events are `Events` (void: no event log).
template <class Events>
using reports_for = std::conditional_t<std::is_void_v<Events>, no_reports, events_reports<Events>>;

// Whether `Reports` reports anything (a host with the event log).
template <class Reports>
inline constexpr bool reports_anything = !std::is_same_v<Reports, no_reports>;

// The fetcher's resolver's report (the header comment): unset, nothing is reported.
struct dns_hook {
  void* context = nullptr;
  void (*answered_fn)(void* context, const char* name, std::uint16_t type,
                      const dns::result& answer) noexcept = nullptr;

  void answered(const char* name, std::uint16_t type, const dns::result& answer) const noexcept {
    if (answered_fn != nullptr)
      answered_fn(context, name, type, answer);
  }

  // The hook to `events` (a host_events), which must outlive every lookup.
  template <class Events>
  static dns_hook to(Events& events) noexcept {
    return {&events, [](void* self, const char* name, std::uint16_t type,
                        const dns::result& answer) noexcept {
              static_cast<Events*>(self)->answered(name, type, answer);
            }};
  }
};

} // namespace vtr::web_host
