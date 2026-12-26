// The UEFI web host's route-table application and its fetcher, whatever the NIC: what
// `web::run<Api>` (<vtr/web/app.hpp>) serves, and what src/host.cpp defines `fetcher_for`
// against without naming a NIC driver. A fetch resolves through the lease's DNS server,
// read at each lookup: before the first lease, and while the lease names none, a lookup
// answers no_servers at once (a fetch's resolver_failure); with web::ipv6 (fetcher6) through
// the lease's server and DHCPv6's, asking AAAA too. Each answer goes to the
// resolver's reports (<vtr/web_host/reports.hpp>): the fetcher's through a dns_hook, which
// the route application sets when it has the event log.
#pragma once

#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/web_host/application.hpp>
#include <vtr/web_host/lease_resolver.hpp>
#include <vtr/web_host/listed_resolver.hpp>
#include <vtr/web_host/reports.hpp>
#include <vtr/web_host/uefi.hpp>

namespace vtr::web_host {
struct ipv6_view; // <vtr/web_host/ipv6_option.hpp>
} // namespace vtr::web_host

namespace vtr::web {

struct ipv6; // <vtr/web/ipv6.hpp>

namespace uefi_host {

using base_resolver = dns::resolver<net::legacy::udp_socket_source, exec::executor, 4>;

// A resolver that follows the host's lease (<vtr/web_host/lease_resolver.hpp>).
template <class Resolver, class Reports>
using lease_resolver = web_host::lease_resolver<Resolver, console_dhcp_host, Reports>;

// The fetcher's resolver: its answers reported through a hook, since web::fetcher's type
// cannot depend on the options.
using resolver_type = lease_resolver<base_resolver, web_host::dns_hook>;
using connector_type =
    dns::connector<resolver_type, net::legacy::tcp_stream_source, exec::executor>;

// With web::ipv6, the fetcher's resolver: over dual-stack sockets, asking the lease's DNS
// server (mapped) and DHCPv6's at each lookup (web_host::listed_resolver), AAAA as well as
// A, its answers reported through the same hook.
using base_resolver6 = dns::resolver<net::legacy::udp6_socket_source, exec::executor, 4>;
using resolver6_type = web_host::listed_resolver<base_resolver6, web_host::dns_hook>;
using connector6_type =
    dns::connector<resolver6_type, net::legacy::tcp6_stream_source, exec::executor>;

} // namespace uefi_host

// What an application's handler names to fetch from another web server (fetch.hpp): without
// web::ipv6 `fetcher`, over IPv4; with it `fetcher6`, which asks AAAA and A and connects
// over either family (web_host::fetcher_of_set refuses the other pairings). A handler names
// the type before the options are seen, so the image chooses it: one built with the event
// log (vtr_app's EVENT_LOG, which defines VTR_WEB_HOST_EVENT_LOG) carries its hook
// (fetch.hpp), any other none, no field and no test per get.
namespace uefi_host {
#ifdef VTR_WEB_HOST_EVENT_LOG
using fetcher_hook = fetch_hook;
#else
using fetcher_hook = no_fetch_hook;
#endif
// What a hookless fetcher and the connectors hold: their references, settings and counters,
// nothing for a report (web_fetch_test's assertion, over the host's own types). A fetch's
// lookup gets its parent through the resolver's dns_hook (reports.hpp), not through these.
using hookless_fetcher = basic_fetcher<connector_type, exec::executor, no_fetch_hook>;
static_assert(sizeof(hookless_fetcher) <=
                  3 * sizeof(void*) + sizeof(fetch_config) + sizeof(fetch_stats),
              "a fetcher without the event log holds no hook");
static_assert(sizeof(hookless_fetcher) + sizeof(fetch_hook) <=
              sizeof(basic_fetcher<connector_type, exec::executor, fetch_hook>));
static_assert(sizeof(connector_type) <=
                  3 * sizeof(void*) + sizeof(dns::connect_config) + sizeof(dns::connector_stats),
              "a connector holds its references, settings and counters alone");
static_assert(sizeof(connector6_type) <= 3 * sizeof(void*) + sizeof(dns::connect_config) +
                                             sizeof(dns::connector_stats) +
                                             sizeof(dns::happy_eyeballs_config),
              "a dual-stack connector holds its racing settings beside those alone");
} // namespace uefi_host
using fetcher = basic_fetcher<uefi_host::connector_type, exec::executor, uefi_host::fetcher_hook>;
using fetcher6 = basic_fetcher<uefi_host::connector6_type, exec::executor, uefi_host::fetcher_hook>;

namespace uefi_host {

// The fetcher over the lease's DNS server, built at its first use (only an application
// whose table takes one calls this, so only its image holds the resolver), its resolver's
// answers reported to `reports` from now on.
fetcher& fetcher_for(machine& running, web_host::dns_hook reports) noexcept;
// As fetcher_for, the fetcher6 of a set with web::ipv6: its resolver asks the lease's
// server and those of `view` (the IPv6 part's, which outlives the image's run).
fetcher6& fetcher6_for(machine& running, web_host::dns_hook reports,
                       const web_host::ipv6_view& view) noexcept;
// The pools fetcher_for's or fetcher6_for's fetcher draws from (an image builds one of
// them): its resolver's and its client's.
struct fetcher_pools {
  const buffer_pool& resolver;
  const buffer_pool& client;
};
// Called only with web::metrics by an application whose table fetches, as fetcher_for is.
fetcher_pools fetcher_pools_of() noexcept;

// `Api` over `State...`: the application `run` gives its service set (option_services,
// <vtr/web_host/uefi_services.hpp>), with the NTP part's clock when `Clock` is
// web::wall_clock (web_host::clock_for), the host view when `View` is web::host_view
// (web_host::view_for: the set sets its hooks) and the fetcher when a route takes one:
// fetcher6 when `V6` (the set has web::ipv6), fetcher otherwise (web_host::fetcher_of_set).
template <class Api, bool V6, class Clock, class View, class... State>
class route_app {
public:
  using fetcher_type = typename web_host::fetcher_of_set<Api, fetcher, fetcher6, V6>::type;
  using application_type = web_host::application<Api, fetcher_type, Clock, View, State...>;

  // `running` and `set` live as the image.
  template <class Services, class... Args>
  route_app(machine& running, Services& set, Args&&... state)
      : app_(fetcher_of(running, set), clock_of(set), std::forward<Args>(state)...) {}

  // The router's counters (web::metrics reads them).
  [[nodiscard]] const web::router_stats& router_stats() const noexcept { return app_.stats(); }
  // The host view (web_host::application::view), with web::stability or web::metrics.
  [[nodiscard]] View& view() noexcept
    requires application_type::viewed
  {
    return app_.view();
  }

  [[nodiscard]] typename application_type::router_type& handler() noexcept {
    return app_.handler();
  }
  // The cause the router gives a handler's web::cause, or null (application::causes).
  [[nodiscard]] web::cause_source* causes() noexcept { return app_.causes(); }
  // The application's state object of type `T`, or null (web_host::application::state).
  template <class T>
  [[nodiscard]] T* state() noexcept {
    return app_.template state<T>();
  }
  // With web::metrics: the fetcher's pools to the set's `registry`, when the table fetches.
  template <class Registry>
  static void list_pools(Registry& registry) noexcept {
    if constexpr (application_type::fetches) {
      const fetcher_pools pools = fetcher_pools_of();
      registry.add("fetch dns", pools.resolver);
      registry.add("fetch", pools.client);
    }
  }

private:
  // The fetcher, its answers reported to the set's event log when it has one.
  template <class Services>
  static typename application_type::fetcher_type* fetcher_of(machine& running,
                                                             Services& set) noexcept {
    if constexpr (!application_type::fetches) {
      (void)running;
      (void)set;
      return nullptr;
    } else {
      web_host::dns_hook reports{};
      if constexpr (!std::is_void_v<typename Services::events_type>)
        reports = web_host::dns_hook::to(*set.events());
      fetcher_type* made = nullptr;
      if constexpr (std::is_same_v<fetcher_type, fetcher6>)
        made = &fetcher6_for(running, reports, set.template part<web::ipv6>().view());
      else
        made = &fetcher_for(running, reports);
      if constexpr (!std::is_void_v<typename Services::events_type>) {
        static_assert(std::is_same_v<fetcher_hook, web::fetch_hook>,
                      "an image with web::event_log is built with vtr_app's EVENT_LOG");
        made->report_to(web_host::fetch_hook_to<web::fetch_hook>(*set.events()));
      }
      return made;
    }
  }
  template <class Services>
  static Clock* clock_of(Services& set) noexcept {
    if constexpr (application_type::clocked)
      return &set.template part<web::ntp>().clock();
    else {
      (void)set;
      return nullptr;
    }
  }

  application_type app_;
};

} // namespace uefi_host

} // namespace vtr::web
