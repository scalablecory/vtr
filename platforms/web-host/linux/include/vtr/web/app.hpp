// The Linux web host: `web::run<Api>(state...)` as a Linux process on io_uring kernel
// sockets (vtr::uring). The host's main (src/main.cpp) parses `--port N` (default 8080)
// and calls vtr::platform::app_main(), whose run serves `Api` on that port until SIGINT
// or SIGTERM, then returns 0 (1 when io_uring or the port is unavailable). The OS owns the
// address and the routes; a fetch resolves through the name servers of /etc/resolv.conf
// (its IPv4 ones, at most three, read once at start: dns::parse_resolv_conf). Every
// secret and seed comes from getrandom(2); responses, plain and secure, carry Date from the
// realtime clock. Hosted: the pools are static, the rest lives in run's frame for the
// process's life. Of the host options (decision 0104, <vtr/web_host/options.hpp>), passed
// among the state, this host serves web::https (<vtr/web/https.hpp>, decision 0103;
// `--https-port N` then replaces its port); web::mdns and web::test_services are not
// served here (their headers do not compile on it).
#pragma once

#include <cstdint>
#include <cstdio>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/uring/ring.hpp>
#include <vtr/web/errors.hpp>
#include <vtr/web_host/application.hpp>
#include <vtr/web_host/hosted_symbols.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::platform {
// The application file's entry, which calls web::run; main calls it.
int app_main() noexcept;
} // namespace vtr::platform

namespace vtr::web {

namespace linux_host {
using resolver_type = dns::resolver<uring::legacy::udp_socket_source, exec::executor, 4>;
using connector_type =
    dns::connector<resolver_type, uring::legacy::tcp_stream_source, exec::executor>;

// The host's options, from the command line (main sets them before app_main).
struct options {
  std::uint16_t port = 8080;
  std::uint16_t https_port = 0; // 0: the application's web::https::port
};
inline options settings;

// SIGINT and SIGTERM blocked and read from a signalfd on the ring (src/host.cpp). Exits
// the process when the signals cannot be blocked.
void install_signals();
// Cancels `stop` when SIGINT or SIGTERM arrives; when the read fails the signals are
// unblocked, so they end the process the default way.
vtr::task<void> watch_signals(uring::ring& ring, io::cancel_source& stop);
// A key from getrandom(2); exits the process when it fails.
random::key new_key();
// The IPv4 name servers of /etc/resolv.conf, in order, into `out`: how many (0 when the
// file cannot be read).
std::size_t system_name_servers(std::span<io::ipv4_address> out) noexcept;

// The system's realtime clock (clock_gettime(2)), a web::date_source: `run` binds it after
// the application's state objects, so the router has a wall clock and every response
// carries Date (RFC 9110 6.6.1). A state object of the application's own that is a
// date_source comes first and wins.
struct realtime_clock {
  [[nodiscard]] std::int64_t unix_time() const noexcept;
};
} // namespace linux_host

// What an application's handler names to fetch from another web server (fetch.hpp).
using fetcher = basic_fetcher<linux_host::connector_type, exec::executor>;
// The error page an application opts into by passing one among its state (errors.hpp,
// decision 0105): its trace named by the process's exported symbols (vtr_app exports them).
using error_page = basic_error_page<web_host::hosted_symbols>;

namespace linux_host {

// The fetcher and what it stands on: the resolver over kernel UDP sockets, the connector
// over kernel TCP, the client's own pool.
struct fetch_parts {
  fetch_parts(uring::ring& ring, exec::executor& ex)
      : sockets(uring::udp_socket_source{&ring}), streams(uring::tcp_stream_source{&ring}),
        resolver(sockets, ex, resolver_pool, dns::config{.seed = new_key()}),
        connector(resolver, streams, ex), fetch(connector, ex, client_pool) {
    io::ipv4_address found[3];
    io::ipv4_endpoint servers[3];
    const std::size_t count = system_name_servers(found);
    for (std::size_t i = 0; i < count; ++i)
      servers[i] = {found[i], dns::server_port};
    resolver.set_servers(std::span(servers, count));
    if (count == 0)
      std::fprintf(stderr, "no IPv4 name server in /etc/resolv.conf: fetches fail\n");
  }
  fixed_buffer_pool<2048, 16> resolver_pool;
  fixed_buffer_pool<8192, 32> client_pool; // two per get: request and response
  uring::legacy::udp_socket_source sockets;
  uring::legacy::tcp_stream_source streams;
  resolver_type resolver;
  connector_type connector;
  fetcher fetch;
};
// No fetcher: the table takes none.
struct no_fetch_parts {
  no_fetch_parts(uring::ring&, exec::executor&) noexcept {}
};

// Every connection's input and response buffers.
inline fixed_buffer_pool<16384, web_host::max_connections + 8> conn_pool;
inline fixed_buffer_pool<4096, web_host::max_connections + 8> resp_pool;

// Plain HTTP alone: the accept loop on the host's port, with the signal watcher.
struct plain_server {
  explicit plain_server(std::tuple<> /*no options*/) noexcept {}
  // Nothing more to open.
  bool open(uring::ring&) noexcept { return true; }
  void announce() const noexcept {}
  template <class Router>
  vtr::task<void> serve(uring::ring& ring, exec::executor& ex,
                        uring::legacy::tcp_listener& listener, Router& router,
                        io::cancel_source& stop) {
    const http::server_config cfg = web_host::server_config();
    http::server_stats stats;
    ex.spawn(watch_signals(ring, stop));
    co_await http::serve(listener, ex, ex, conn_pool, resp_pool, router, cfg, stats,
                         web_host::max_connections, stop.token());
  }
};

// No NTP part: the application did not pass web::ntp.
struct no_ntp_part {
  template <class Options>
  no_ntp_part(uring::ring& /*ring*/, exec::executor& /*ex*/, const Options& /*options*/) noexcept {}
  web_host::no_clock* clock() noexcept { return nullptr; }
  void start(exec::executor& /*ex*/, io::cancel_token /*stop*/) noexcept {}
};
// The NTP part for host clock `Clock` (web_host::clock_for): <vtr/web_host/host_ntp.hpp>
// gives web::wall_clock's.
template <class Clock>
struct ntp_part_for {
  using type = no_ntp_part;
};

// The application over `State...` with host clock `Clock`: with web::ntp the NTP clock is
// the Date source; without it, the realtime clock, bound after the state.
template <class Api, class Clock, class... State>
using application_for =
    std::conditional_t<std::is_same_v<Clock, web_host::no_clock>,
                       web_host::application<Api, fetcher, Clock, State..., realtime_clock>,
                       web_host::application<Api, fetcher, Clock, State...>>;

// What every run shares: the ring, the executor, the HTTP listener on settings.port, the
// fetcher's parts when the table takes one, the NTP part with web::ntp among `options`,
// and the application over `state` and the host clock (`Clock`: the NTP clock, else the
// realtime one); then `server` opens what else it serves (false: run returns 1), and
// serves until a signal. Both servers answer through that one application's router.
template <class Api, class Clock, class Server, class Options, class... State>
int run_with(Server& server, const Options& options, State&&... state) {
  using application_type = application_for<Api, Clock, std::decay_t<State>...>;
  static_assert(
      requires(const typename application_type::router_type& r) { r.unix_time(); },
      "the router has the host's wall clock, so responses carry Date");
  using parts_type = std::conditional_t<application_type::fetches, fetch_parts, no_fetch_parts>;
  using ntp_type = typename ntp_part_for<Clock>::type;
  install_signals();
  uring::sized_ring<> ring;
  if (!ring.init()) {
    std::fprintf(stderr, "io_uring is not available\n");
    return 1;
  }
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  auto listener = uring::legacy::listen(ring, {io::ipv4_address::any(), settings.port});
  if (!listener) {
    std::fprintf(stderr, "cannot listen on port %u\n", unsigned{settings.port});
    return 1;
  }
  if (!server.open(ring))
    return 1;
  parts_type parts(ring, ex);
  fetcher* fetch = nullptr;
  if constexpr (application_type::fetches)
    fetch = &parts.fetch;
  ntp_type time(ring, ex, options);
  // Built in place (a prvalue): the application is neither copied nor moved.
  auto app = [&] {
    if constexpr (application_type::clocked)
      return application_type(fetch, time.clock(), std::forward<State>(state)...);
    else
      return application_type(fetch, time.clock(), std::forward<State>(state)..., realtime_clock{});
  }();
  std::printf("serving on http://127.0.0.1:%u/\n", unsigned{listener->local_endpoint().port()});
  server.announce();
  std::fflush(stdout);
  io::cancel_source stop;
  time.start(ex, stop.token());
  exec::run(ex, server.serve(ring, ex, *listener, app.handler(), stop), ring);
  // The connections end on the stop; the ring must not resume them after the executor.
  stop.request_cancel();
  exec::drain(ex, ring);
  return 0;
}

// The server for a set of host options (web::ntp aside, which its own part serves):
// plain_server for none; <vtr/web_host/host_https.hpp> gives web::https's. This host serves
// no other option.
template <class... Options>
struct server_for;
// No option: plain HTTP.
template <>
struct server_for<> {
  using type = plain_server;
};
// server_for over a std::tuple of the options' const references.
template <class Tuple>
struct server_of;
// The tuple's option types, to server_for.
template <class... Options>
struct server_of<std::tuple<const Options&...>> {
  using type = typename server_for<Options...>::type;
};

} // namespace linux_host

// Serves `Api` over the state among `args`, with the host options among them, until a
// signal (see the header comment).
template <class Api, class... Args>
int run(Args&&... args) {
  return web_host::split_options(
      []<class... Options, class... State>(std::tuple<const Options&...> options,
                                           State&&... state) {
        const auto served = web_host::without_option<ntp>(options);
        typename linux_host::server_of<std::remove_const_t<decltype(served)>>::type server(served);
        return linux_host::run_with<Api, web_host::clock_for<Options...>>(
            server, options, std::forward<State>(state)...);
      },
      std::forward<Args>(args)...);
}

} // namespace vtr::web
