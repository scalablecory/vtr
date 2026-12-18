// The UEFI web host's route-table application and its fetcher, whatever the NIC: what
// `web::run<Api>` (<vtr/web/app.hpp>) serves, and what src/host.cpp defines `fetcher_for`
// against without naming a NIC driver. A fetch resolves through the lease's DNS server,
// read at each lookup: before the first lease, and while the lease names none, a lookup
// answers no_servers at once (a fetch's resolver_failure). Each answer goes to the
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
#include <vtr/web_host/reports.hpp>
#include <vtr/web_host/uefi.hpp>

namespace vtr::web {

namespace uefi_host {

using base_resolver = dns::resolver<net::legacy::udp_socket_source, exec::executor, 4>;

// A resolver that follows the lease: before each lookup it gives `Resolver` the lease's
// DNS server when that changed, and answers no_servers without asking when there is none.
// Each answer is reported to `Reports`.
template <class Resolver, class Reports>
class lease_resolver {
public:
  using endpoint = typename Resolver::endpoint;
  // `resolver` and `host` must outlive this.
  lease_resolver(Resolver& resolver, const console_dhcp_host& host) noexcept
      : resolver_(&resolver), host_(&host) {}

  // Where the answers go from now on (the host, once its event log is built).
  void report_to(const Reports& reports) noexcept { reports_ = reports; }

  // As Resolver::resolve, with the server from the current lease.
  vtr::task<dns::result> resolve(const char* name, std::uint16_t type, io::cancel_token stop) {
    const io::ipv4_address server = host_->dns_server();
    if (server != current_) {
      current_ = server;
      const io::ipv4_endpoint to{server, dns::server_port};
      resolver_->set_servers(server == io::ipv4_address{} ? std::span<const io::ipv4_endpoint>{}
                                                          : std::span(&to, 1));
    }
    dns::result answer;
    if (server == io::ipv4_address{})
      answer.code = dns::status::no_servers;
    else
      answer = co_await resolver_->resolve(name, type, stop);
    reports_.answered(name, type, answer);
    co_return answer;
  }

private:
  Resolver* resolver_;
  const console_dhcp_host* host_;
  io::ipv4_address current_{};              // the server last given to the resolver
  [[no_unique_address]] Reports reports_{}; // set by report_to
};

// The fetcher's resolver: its answers reported through a hook, since web::fetcher's type
// cannot depend on the options.
using resolver_type = lease_resolver<base_resolver, web_host::dns_hook>;
using connector_type =
    dns::connector<resolver_type, net::legacy::tcp_stream_source, exec::executor>;

} // namespace uefi_host

// What an application's handler names to fetch from another web server (fetch.hpp).
using fetcher = basic_fetcher<uefi_host::connector_type, exec::executor>;

namespace uefi_host {

// The fetcher over the lease's DNS server, built at its first use (only an application
// whose table takes one calls this, so only its image holds the resolver), its resolver's
// answers reported to `reports` from now on.
fetcher& fetcher_for(machine& running, web_host::dns_hook reports) noexcept;

// `Api` over `State...`: the application `run` gives its service set (option_services,
// <vtr/web_host/uefi_services.hpp>), with the NTP part's clock when `Clock` is
// web::wall_clock (web_host::clock_for), the host view when `View` is web::host_view
// (web_host::view_for: the set sets its hooks) and the fetcher when a route takes one.
template <class Api, class Clock, class View, class... State>
class route_app {
public:
  using application_type = web_host::application<Api, fetcher, Clock, View, State...>;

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
  // The application's state object of type `T`, or null (web_host::application::state).
  template <class T>
  [[nodiscard]] T* state() noexcept {
    return app_.template state<T>();
  }

private:
  // The fetcher, its answers reported to the set's event log when it has one.
  template <class Services>
  static fetcher* fetcher_of(machine& running, Services& set) noexcept {
    if constexpr (!application_type::fetches) {
      (void)running;
      (void)set;
      return nullptr;
    } else if constexpr (std::is_void_v<typename Services::events_type>) {
      (void)set;
      return &fetcher_for(running, {});
    } else {
      return &fetcher_for(running, web_host::dns_hook::to(*set.events()));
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
