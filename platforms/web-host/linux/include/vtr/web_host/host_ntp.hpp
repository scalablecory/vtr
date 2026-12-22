// The Linux host's part for web::ntp (decision 0108 items 8 to 12), which <vtr/web/ntp.hpp>
// includes: the common NTP service (<vtr/web_host/ntp_service.hpp>) on kernel UDP sockets
// over the ring (dual-stack with web::ipv6), resolving the pool's name through a resolver
// of its own at the name servers of /etc/resolv.conf (its IPv4 ones; with web::ipv6 those
// of both families), both keyed from getrandom(2). With web::event_log the
// service's events and each answer go to the log (reported_resolver.hpp; run_with points
// the part at it, report_to). It disciplines its own clock, web::wall_clock, over the
// executor's monotonic clock, and never sets the system's: the realtime clock is left
// alone, and the NTP clock is the router's Date source.
#pragma once

#include <cstdio>
#include <span>
#include <tuple>
#include <type_traits>
#include <vtr/dns/resolver.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/uring/net6.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/ntp_option.hpp>
#include <vtr/web_host/ntp_service.hpp>
#include <vtr/web_host/reported_resolver.hpp>

namespace vtr::web::linux_host {

// The NTP service with its resolver and sockets, reporting to `Reports`: built by run_with
// after the ring and the executor, before the application whose router refers to its clock.
// With web::ipv6 (`V6`) the sockets are dual-stack: the resolver asks every name server of
// resolv.conf (an IPv4 one at its mapped address; decision 0108 item 33), the pool takes
// AAAA records, then A records mapped when there is no AAAA (dns::named_pool), and the
// sources are polled over either family. With web::stability (`Stable`) the service keeps the
// clock's stability record (decision 0116).
template <class Reports, bool V6, bool Stable>
class ntp_part {
public:
  using sockets_type =
      std::conditional_t<V6, uring::legacy::udp6_socket_source, uring::legacy::udp_socket_source>;
  using base_type = std::conditional_t<V6, resolver6_type, resolver_type>;
  using lookup_type = web_host::reported_t<base_type, Reports>;
  using service_type = web_host::ntp_service<sockets_type, exec::executor, lookup_type, Reports,
                                             typename web_host::stability_record_for<Stable>::type>;

  // `ring`, `ex` and the option among `options` must outlive this.
  template <class... Options>
  ntp_part(uring::ring& ring, exec::executor& ex, std::tuple<const Options&...> options)
      : sockets_(source(ring)), resolver_(sockets_, ex, resolver_pool_, resolver_config()),
        reporter_(resolver_),
        service_(sockets_, ex, lookups(), std::get<const web::ntp&>(options), new_key()) {
    std::size_t count = 0;
    if constexpr (V6) {
      io::ipv6_endpoint servers[3];
      count = dual_name_servers(true, servers);
      resolver_.set_servers(std::span(servers, count));
    } else {
      io::ipv4_address found[3];
      io::ipv4_endpoint servers[3];
      count = system_name_servers(found);
      for (std::size_t i = 0; i < count; ++i)
        servers[i] = {found[i], dns::server_port};
      resolver_.set_servers(std::span(servers, count));
    }
    if (count == 0)
      std::fprintf(stderr, "no %sname server in /etc/resolv.conf: NTP has no sources\n",
                   V6 ? "" : "IPv4 ");
  }
  ntp_part(const ntp_part&) = delete;
  ntp_part& operator=(const ntp_part&) = delete;

  // Where the service's events and the answers go (run_with, with web::event_log).
  void report_to(const Reports& reports) noexcept {
    if constexpr (web_host::reports_anything<Reports>) {
      reporter_.report_to(reports);
      service_.report_to(reports);
    }
  }

  [[nodiscard]] web::wall_clock* clock() noexcept { return &service_.clock(); }
  // With web::stability: the service's record to the application's view (run_with).
  void show_stability(web::host_view& view) const noexcept
    requires Stable
  {
    service_.show_stability(view);
  }
  // Spawns the client's polls and the pool's upkeep on `ex` until `stop`.
  void start(exec::executor& ex, io::cancel_token stop) {
    ex.spawn(service_.poll(stop));
    ex.spawn(service_.keep(stop));
  }

private:
  // What the service resolves through: the reporting wrapper, or the resolver itself.
  lookup_type& lookups() noexcept {
    if constexpr (web_host::reports_anything<Reports>)
      return reporter_;
    else
      return resolver_;
  }

  // The resolver's config: a key from getrandom(2), and settings.dns_timeout_ms
  // (--dns-timeout-ms) as its timeout when given.
  static dns::config resolver_config() {
    dns::config c{.seed = new_key()};
    if (settings.dns_timeout_ms != 0)
      c.timeout = time::milliseconds(settings.dns_timeout_ms);
    return c;
  }

  static sockets_type source(uring::ring& ring) noexcept {
    if constexpr (V6)
      return sockets_type(uring::udp6_socket_source{&ring});
    else
      return sockets_type(uring::udp_socket_source{&ring});
  }

  paged_buffer_pool<> resolver_pool_{2048}; // from the system pages on first use
  sockets_type sockets_;
  base_type resolver_;
  [[no_unique_address]] web_host::reporter_t<base_type, Reports> reporter_;
  service_type service_; // after the resolver it refers to
};

// The part for web::ntp's clock, dual-stack with web::ipv6 (`V6`).
template <class Reports, bool V6, bool Stable>
struct ntp_part_for<web::wall_clock, Reports, V6, Stable> {
  using type = ntp_part<Reports, V6, Stable>;
};

} // namespace vtr::web::linux_host
