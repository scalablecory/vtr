// The UEFI web host: `web::run<Api>(state...)` as a bootable image on x86_64-uefi or
// aarch64-uefi, through the platforms' arch-neutral names (decision 0036). What the host
// does without the application (src/host.cpp): seeds the root generator from the
// platform's entropy (RDSEED or RDRAND, RNDR) and refuses to start without it; finds
// virtio-net on PCI, wires its MSI-X to the executor's interrupt source and builds the
// native stack; runs the DHCP client; serves `Api` on port 80; and prints the boot timing,
// the NIC, the leased address and readiness to the serial console. A fetch resolves
// through the lease's DNS server, read at each lookup: before the first lease, and while
// the lease names none, a lookup answers no_servers at once (a fetch's resolver_failure).
// `run` returns only when the image cannot start (1); the image then halts.
#pragma once

#include <cstdint>
#include <span>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/web_host/application.hpp>

namespace vtr::web {

namespace uefi_host {

// The DHCP host: applies the lease to the stack (as net::dhcp_host_adapter does) and
// prints the address it gives on the console, with the time since power-on. Mirrored in
// examples/web-app/native.hpp (notifying_dhcp_host): change both.
class console_dhcp_host : public net::dhcp_host_adapter {
public:
  explicit console_dhcp_host(net::stack& st) noexcept : dhcp_host_adapter(st), stack_(&st) {}
  template <class Lease>
  void bind(const Lease& lease) noexcept {
    dhcp_host_adapter::bind(lease);
    dns_ = lease.dns;
    changed();
  }
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
    dns_ = {};
    changed();
  }
  // The lease's DNS server; unspecified before a lease, after one is given up, or when the
  // lease names none.
  [[nodiscard]] io::ipv4_address dns_server() const noexcept { return dns_; }

private:
  void changed() const noexcept;
  net::stack* stack_;
  io::ipv4_address dns_{}; // the bound lease's DNS server; bind and unbind change it
};

using dhcp_client = dhcp::client<net::legacy::udp_socket, exec::executor, console_dhcp_host>;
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

// The running machine: what start() brought up, for the image's life.
struct machine {
  exec::executor& ex;
  net::stack& stack;
  dhcp_client& dhcp;
  console_dhcp_host& host;
};

// Brings the machine up (see the header comment); null, with the reason on the console,
// when it cannot start.
machine* start() noexcept;
// Every connection's input and response buffers.
buffer_pool& conn_pool() noexcept;
buffer_pool& resp_pool() noexcept;
// Runs `serving` with the receive loop, the DHCP client and the link watch until it ends.
void run_loop(machine& running, vtr::task<void> serving, io::cancel_source& stop) noexcept;

} // namespace uefi_host

// What an application's handler names to fetch from another web server (fetch.hpp).
using fetcher = basic_fetcher<uefi_host::connector_type, exec::executor>;

namespace uefi_host {

// The fetcher over the lease's DNS server, built at its first use (only an application
// whose table takes one calls this, so only its image holds the resolver).
fetcher& fetcher_for(machine& running) noexcept;

// The accept loop, owning its listener.
template <class Router>
vtr::task<void> serve(net::legacy::tcp_listener listener, machine& running, Router& router,
                      io::cancel_token stop) {
  static const http::server_config cfg = web_host::server_config();
  static http::server_stats stats;
  co_await http::serve(listener, running.ex, running.ex, conn_pool(), resp_pool(), router, cfg,
                       stats, web_host::max_connections, stop);
}

} // namespace uefi_host

// Serves `Api` over `state` on port 80 (see the header comment).
template <class Api, class... State>
int run(State&&... state) {
  using application_type = web_host::application<Api, fetcher, std::decay_t<State>...>;
  uefi_host::machine* m = uefi_host::start();
  if (m == nullptr)
    return 1;
  fetcher* fetch = nullptr;
  if constexpr (application_type::fetches)
    fetch = &uefi_host::fetcher_for(*m);
  static application_type app(fetch, std::forward<State>(state)...);
  auto listener = net::legacy::tcp_listen(m->stack, 80);
  if (!listener) {
    platform::print("cannot listen on port 80\n");
    return 1;
  }
  io::cancel_source stop;
  uefi_host::run_loop(*m, uefi_host::serve(std::move(*listener), *m, app.handler(), stop.token()),
                      stop);
  return 0;
}

} // namespace vtr::web
