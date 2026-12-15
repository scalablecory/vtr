// The simulated host's part for web::ntp (decision 0108 items 8 to 12), which
// <vtr/web/ntp.hpp> includes: the common NTP service (<vtr/web_host/ntp_service.hpp>) on
// the environment's stack and executor, resolving the pool's name through a resolver of
// its own at the environment's DNS server, keyed from its seed. With web::event_log the
// service's events and each answer go to the log (reported_resolver.hpp; the set points the
// part at it, report_to). The environment's `clock` and `ntp` point at the service's clock
// and counters. With the environment's `rtc` set, the clock is seeded from it as the UEFI
// hosts seed theirs from the firmware's (rtc_seed.hpp).
#pragma once

#include <optional>
#include <span>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/listed_resolver.hpp>
#include <vtr/web_host/ntp_option.hpp>
#include <vtr/web_host/ntp_service.hpp>
#include <vtr/web_host/reported_resolver.hpp>
#include <vtr/web_host/rtc_seed.hpp>

namespace vtr::web::sim_host {

// The NTP part of the set over `Context` (<vtr/web/app.hpp>). With web::ipv6 in the set its
// sockets are dual-stack: the resolver asks the environment's DNS server (mapped) and
// DHCPv6's (web_host::listed_resolver over the IPv6 part's view), the pool takes AAAA then A
// records, and the sources are polled over either family.
template <class Context>
class option_part<web::ntp, Context> {
public:
  static constexpr bool dual = Context::template has<ipv6>;
  using reports_type = reports_of<Context>;
  using sockets_type =
      std::conditional_t<dual, net::legacy::udp6_socket_source, net::legacy::udp_socket_source>;
  using base_type =
      std::conditional_t<dual, dns::resolver<sockets_type, exec::executor, 4>, resolver_type>;
  using lookup_type = std::conditional_t<dual, web_host::listed_resolver<base_type, reports_type>,
                                         web_host::reported_t<resolver_type, reports_type>>;
  using service_type =
      web_host::ntp_service<sockets_type, exec::executor, lookup_type, reports_type>;

  explicit option_part(const Context& context)
      : env_(&context.env), ex_(context.env.ex), sockets_(source(*context.env.stack)),
        resolver_(sockets_, *context.env.ex, resolver_pool_,
                  dns::config{.seed = key(context.env, 0x6e74705f646e735full)}),
        reporter_(reporter_of(resolver_)),
        service_(sockets_, *context.env.ex, lookups(), context.template option<web::ntp>(),
                 key(context.env, 0x6e74705f6e6f6e63ull)) {
    if constexpr (!dual) {
      if (context.env.dns_server != io::ipv4_address{}) {
        const io::ipv4_endpoint server{context.env.dns_server, dns::server_port};
        resolver_.set_servers(std::span(&server, 1));
      }
    }
    context.env.clock = &service_.clock();
    context.env.ntp = &service_.events();
    if (context.env.rtc)
      seed_ = web_host::seed_clock(service_.clock(), *context.env.rtc);
  }
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // Where the service's events and the answers go (the set, with web::event_log).
  void report_to(const reports_type& reports) noexcept
    requires web_host::reports_anything<reports_type>
  {
    reporter_.report_to(reports);
    service_.report_to(reports);
    if (seed_)
      reports.ntp_seeded(*seed_);
  }

  // How often, with web::ipv6, the part looks for a DNS server before the pool's first
  // lookup (the UEFI host's lease_check).
  static constexpr time::duration server_check = time::milliseconds(250);

  // The pool's upkeep beside the client's polls until `stop`, then the socket closed: the
  // environment, which owns this, goes after the simulated stack. With web::ipv6 the upkeep
  // starts once there is a DNS server (the environment's, or DHCPv6's on an IPv6-only
  // link), as the UEFI host's waits for its lease.
  vtr::task<void> run(io::cancel_token stop) {
    if constexpr (dual) {
      ex_->spawn(keep_once_served(stop));
    } else {
      ex_->spawn(service_.keep(stop));
    }
    co_await service_.poll(stop);
    service_.close();
  }

  // With web::ipv6: where DHCPv6's DNS servers are (the set, once every part is built).
  void use_ipv6(const web_host::ipv6_view& view) noexcept
    requires dual
  {
    view_ = &view;
  }

  [[nodiscard]] web::wall_clock& clock() noexcept { return service_.clock(); }
  [[nodiscard]] const service_type& service() const noexcept { return service_; }

private:
  struct no_view {};
  // Without web::ipv6 the lookups report through web_host::reported_t; with it the
  // listed_resolver reports itself.
  using reporter_type = std::conditional_t<dual, web_host::listed_resolver<base_type, reports_type>,
                                           web_host::reporter_t<resolver_type, reports_type>>;

  // The pool's upkeep, once a DNS server is known.
  vtr::task<void> keep_once_served(io::cancel_token stop)
    requires dual
  {
    while (!stop.requested() && !reporter_.has_servers())
      co_await io::pause_until(*ex_, ex_->now() + server_check, stop);
    if (!stop.requested())
      co_await service_.keep(stop);
  }
  // A key of its own from the environment's seed.
  static random::key key(const environment& env, std::uint64_t salt) noexcept {
    return random::key{env.seed.k0 ^ salt, env.seed.k1};
  }
  static sockets_type source(net::stack& st) noexcept {
    if constexpr (dual)
      return sockets_type(net::udp6_socket_source{&st});
    else
      return sockets_type(net::udp_socket_source{&st});
  }
  reporter_type reporter_of(base_type& resolver) noexcept {
    if constexpr (dual)
      return reporter_type(resolver, &servers, this);
    else
      return reporter_type(resolver);
  }
  // What the service resolves through: the reporting wrapper, or the resolver itself.
  lookup_type& lookups() noexcept {
    if constexpr (dual || web_host::reports_anything<reports_type>)
      return reporter_;
    else
      return resolver_;
  }
  // The DNS servers now (web_host::server_list_fn): the environment's, mapped, then
  // DHCPv6's.
  static std::size_t servers(const void* self,
                             std::span<io::ipv6_address, web_host::max_listed_servers> out) noexcept
    requires dual
  {
    const auto* part = static_cast<const option_part*>(self);
    std::size_t count = 0;
    if (part->env_->dns_server != io::ipv4_address{})
      out[count++] = io::ipv6_address::mapped(part->env_->dns_server);
    if (part->view_ != nullptr)
      for (const auto& server : part->view_->dns_servers())
        if (count < out.size())
          out[count++] = server;
    return count;
  }

  environment* env_;
  exec::executor* ex_;
  fixed_buffer_pool<2048, 4> resolver_pool_;
  sockets_type sockets_;
  base_type resolver_;
  [[no_unique_address]] reporter_type reporter_;
  // With web::ipv6: the IPv6 part's view (DHCPv6's DNS servers), set by use_ipv6.
  [[no_unique_address]] std::conditional_t<dual, const web_host::ipv6_view*, no_view> view_{};
  service_type service_;                   // after the resolver it refers to
  std::optional<web_host::rtc_seed> seed_; // how the clock was seeded; empty: no RTC
};

} // namespace vtr::web::sim_host
