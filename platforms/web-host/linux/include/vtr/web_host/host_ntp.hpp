// The Linux host's part for web::ntp (decision 0108 items 8 to 12), which <vtr/web/ntp.hpp>
// includes: the common NTP service (<vtr/web_host/ntp_service.hpp>) on kernel UDP sockets
// over the ring, resolving the pool's name through a resolver of its own at the name
// servers of /etc/resolv.conf, both keyed from getrandom(2). With web::event_log the
// service's events and each answer go to the log (reported_resolver.hpp; run_with points
// the part at it, report_to). It disciplines its own clock, web::wall_clock, over the
// executor's monotonic clock, and never sets the system's: the realtime clock is left
// alone, and the NTP clock is the router's Date source.
#pragma once

#include <cstdio>
#include <span>
#include <tuple>
#include <vtr/dns/resolver.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/ntp_option.hpp>
#include <vtr/web_host/ntp_service.hpp>
#include <vtr/web_host/reported_resolver.hpp>

namespace vtr::web::linux_host {

// The NTP service with its resolver and sockets, reporting to `Reports`: built by run_with
// after the ring and the executor, before the application whose router refers to its clock.
template <class Reports>
class ntp_part {
public:
  using lookup_type = web_host::reported_t<resolver_type, Reports>;
  using service_type =
      web_host::ntp_service<uring::legacy::udp_socket_source, exec::executor, lookup_type, Reports>;

  // `ring`, `ex` and the option among `options` must outlive this.
  template <class... Options>
  ntp_part(uring::ring& ring, exec::executor& ex, std::tuple<const Options&...> options)
      : sockets_(uring::udp_socket_source{&ring}),
        resolver_(sockets_, ex, resolver_pool_, dns::config{.seed = new_key()}),
        reporter_(resolver_),
        service_(sockets_, ex, lookups(), std::get<const web::ntp&>(options), new_key()) {
    io::ipv4_address found[3];
    io::ipv4_endpoint servers[3];
    const std::size_t count = system_name_servers(found);
    for (std::size_t i = 0; i < count; ++i)
      servers[i] = {found[i], dns::server_port};
    resolver_.set_servers(std::span(servers, count));
    if (count == 0)
      std::fprintf(stderr, "no IPv4 name server in /etc/resolv.conf: NTP has no sources\n");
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

  fixed_buffer_pool<2048, 4> resolver_pool_;
  uring::legacy::udp_socket_source sockets_;
  resolver_type resolver_;
  [[no_unique_address]] web_host::reporter_t<resolver_type, Reports> reporter_;
  service_type service_; // after the resolver it refers to
};

// The part for web::ntp's clock.
template <class Reports>
struct ntp_part_for<web::wall_clock, Reports> {
  using type = ntp_part<Reports>;
};

} // namespace vtr::web::linux_host
