// The simulated host's part for web::ntp (decision 0108 items 8 to 12), which
// <vtr/web/ntp.hpp> includes: the common NTP service (<vtr/web_host/ntp_service.hpp>) on
// the environment's stack and executor, resolving the pool's name through a resolver of
// its own at the environment's DNS server, keyed from its seed, each answer reported to the
// event log's DNS hook (reported_resolver.hpp). The environment's `clock`
// and `ntp` point at the service's clock and counters.
#pragma once

#include <span>
#include <vtr/dns/resolver.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/ntp_option.hpp>
#include <vtr/web_host/ntp_service.hpp>
#include <vtr/web_host/reported_resolver.hpp>

namespace vtr::web::sim_host {

// The NTP part of the set over `Context` (<vtr/web/app.hpp>).
template <class Context>
class option_part<web::ntp, Context> {
public:
  using service_type = web_host::ntp_service<net::legacy::udp_socket_source, exec::executor,
                                             web_host::reported_resolver<resolver_type>>;

  explicit option_part(const Context& context)
      : ex_(context.env.ex), sockets_(net::udp_socket_source{context.env.stack}),
        resolver_(sockets_, *context.env.ex, resolver_pool_,
                  dns::config{.seed = key(context.env, 0x6e74705f646e735full)}),
        reported_(resolver_),
        service_(sockets_, *context.env.ex, reported_, context.template option<web::ntp>(),
                 key(context.env, 0x6e74705f6e6f6e63ull)) {
    if (context.env.dns_server != io::ipv4_address{}) {
      const io::ipv4_endpoint server{context.env.dns_server, dns::server_port};
      resolver_.set_servers(std::span(&server, 1));
    }
    context.env.clock = &service_.clock();
    context.env.ntp = &service_.events();
  }
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // The pool's upkeep beside the client's polls until `stop`, then the socket closed: the
  // environment, which owns this, goes after the simulated stack.
  vtr::task<void> run(io::cancel_token stop) {
    ex_->spawn(service_.keep(stop));
    co_await service_.poll(stop);
    service_.close();
  }

  [[nodiscard]] web::wall_clock& clock() noexcept { return service_.clock(); }
  [[nodiscard]] const service_type& service() const noexcept { return service_; }

private:
  // A key of its own from the environment's seed.
  static random::key key(const environment& env, std::uint64_t salt) noexcept {
    return random::key{env.seed.k0 ^ salt, env.seed.k1};
  }

  exec::executor* ex_;
  fixed_buffer_pool<2048, 4> resolver_pool_;
  net::legacy::udp_socket_source sockets_;
  resolver_type resolver_;
  web_host::reported_resolver<resolver_type> reported_; // the event log's DNS hook
  service_type service_;                                // after the resolver it refers to
};

} // namespace vtr::web::sim_host
