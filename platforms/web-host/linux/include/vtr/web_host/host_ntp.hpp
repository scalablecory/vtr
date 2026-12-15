// The Linux host's part for web::ntp (decision 0108 items 8 to 12), which <vtr/web/ntp.hpp>
// includes: the common NTP service (<vtr/web_host/ntp_service.hpp>) on kernel UDP sockets
// over the ring, resolving the pool's name through a resolver of its own at the name
// servers of /etc/resolv.conf, both keyed from getrandom(2), each answer reported to the
// event log's DNS hook (reported_resolver.hpp). It disciplines its own clock,
// web::wall_clock, over the executor's monotonic clock, and never sets the system's: the
// realtime clock is left alone, and the NTP clock is the router's Date source.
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

// The NTP service with its resolver and sockets: built by run_with after the ring and the
// executor, before the application whose router refers to its clock.
class ntp_part {
public:
  using service_type = web_host::ntp_service<uring::legacy::udp_socket_source, exec::executor,
                                             web_host::reported_resolver<resolver_type>>;

  // `ring`, `ex` and the option among `options` must outlive this.
  template <class... Options>
  ntp_part(uring::ring& ring, exec::executor& ex, std::tuple<const Options&...> options)
      : sockets_(uring::udp_socket_source{&ring}),
        resolver_(sockets_, ex, resolver_pool_, dns::config{.seed = new_key()}),
        reported_(resolver_),
        service_(sockets_, ex, reported_, std::get<const web::ntp&>(options), new_key()) {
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

  [[nodiscard]] web::wall_clock* clock() noexcept { return &service_.clock(); }
  // Spawns the client's polls and the pool's upkeep on `ex` until `stop`.
  void start(exec::executor& ex, io::cancel_token stop) {
    ex.spawn(service_.poll(stop));
    ex.spawn(service_.keep(stop));
  }

private:
  fixed_buffer_pool<2048, 4> resolver_pool_;
  uring::legacy::udp_socket_source sockets_;
  resolver_type resolver_;
  web_host::reported_resolver<resolver_type> reported_; // the event log's DNS hook
  service_type service_;                                // after the resolver it refers to
};

// The part for web::ntp's clock.
template <>
struct ntp_part_for<web::wall_clock> {
  using type = ntp_part;
};

} // namespace vtr::web::linux_host
