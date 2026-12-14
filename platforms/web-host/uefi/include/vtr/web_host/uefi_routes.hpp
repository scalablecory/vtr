// The UEFI web host's route-table service set and its fetcher, whatever the NIC: what
// `web::run<Api>` (<vtr/web/app.hpp>) runs, and what src/host.cpp defines `fetcher_for`
// against without naming a NIC driver. A fetch resolves through the lease's DNS server,
// read at each lookup: before the first lease, and while the lease names none, a lookup
// answers no_servers at once (a fetch's resolver_failure).
#pragma once

#include <cstdint>
#include <span>
#include <utility>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/web_host/application.hpp>
#include <vtr/web_host/uefi.hpp>

namespace vtr::web {

namespace uefi_host {

using base_resolver = dns::resolver<net::legacy::udp_socket_source, exec::executor, 4>;

// A resolver that follows the lease: before each lookup it gives `Resolver` the lease's
// DNS server when that changed, and answers no_servers without asking when there is none.
template <class Resolver>
class lease_resolver {
public:
  // `resolver` and `host` must outlive this.
  lease_resolver(Resolver& resolver, const console_dhcp_host& host) noexcept
      : resolver_(&resolver), host_(&host) {}

  // As Resolver::resolve, with the server from the current lease.
  vtr::task<dns::result> resolve(const char* name, std::uint16_t type, io::cancel_token stop) {
    const io::ipv4_address server = host_->dns_server();
    if (server != current_) {
      current_ = server;
      const io::ipv4_endpoint to{server, dns::server_port};
      resolver_->set_servers(server == io::ipv4_address{} ? std::span<const io::ipv4_endpoint>{}
                                                          : std::span(&to, 1));
    }
    if (server == io::ipv4_address{}) {
      dns::result none;
      none.code = dns::status::no_servers;
      co_return none;
    }
    co_return co_await resolver_->resolve(name, type, stop);
  }

private:
  Resolver* resolver_;
  const console_dhcp_host* host_;
  io::ipv4_address current_{}; // the server last given to the resolver
};

using resolver_type = lease_resolver<base_resolver>;
using connector_type =
    dns::connector<resolver_type, net::legacy::tcp_stream_source, exec::executor>;

} // namespace uefi_host

// What an application's handler names to fetch from another web server (fetch.hpp).
using fetcher = basic_fetcher<uefi_host::connector_type, exec::executor>;

namespace uefi_host {

// The fetcher over the lease's DNS server, built at its first use (only an application
// whose table takes one calls this, so only its image holds the resolver).
fetcher& fetcher_for(machine& running) noexcept;

// `Api` over `State...` on port 80: the service set `run` gives the machine
// (<vtr/web_host/uefi.hpp>).
template <class Api, class... State>
class route_services {
public:
  using application_type = web_host::application<Api, fetcher, State...>;

  template <class... Args>
  explicit route_services(machine& running, Args&&... state)
      : machine_(&running), app_(fetcher_of(running), std::forward<Args>(state)...),
        listener_(listen_or_panic(running.stack, 80)) {}

  // The accept loop, until `stop`.
  vtr::task<void> run(io::cancel_token stop) {
    static const http::server_config cfg = web_host::server_config();
    co_await http::serve(listener_, machine_->ex, machine_->ex, conn_pool(), resp_pool(),
                         app_.handler(), cfg, stats_, web_host::max_connections, stop);
  }

private:
  static fetcher* fetcher_of(machine& running) noexcept {
    if constexpr (application_type::fetches)
      return &fetcher_for(running);
    else {
      (void)running;
      return nullptr;
    }
  }

  machine* machine_;
  application_type app_;
  net::legacy::tcp_listener listener_; // port 80
  http::server_stats stats_{};
};

} // namespace uefi_host

} // namespace vtr::web
