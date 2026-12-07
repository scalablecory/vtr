// The M1 web application, written once against capabilities the composition root
// supplies (decision 0009: static composition). It answers mDNS for its host name and serves
// HTTP/1.1 with a greeting and its uptime. Network configuration is itself a capability:
// a composition that owns addressing (native stack) provides configure_network() and the
// app runs it alongside; one where the OS owns addressing (Linux sockets) provides none,
// and no DHCP code is instantiated.
//
// Env requirements:
//   timers()      an io::timer_service (also the clock for uptime)
//   spawner()     an http::spawner for connection tasks
//   http_listener()  an io::stream_listener
//   mdns_socket() an io::datagram_socket on port 5353, joined to 224.0.0.251
//   address()     the interface's current IPv4 address (any() while unconfigured)
//   conn_pool(), resp_pool(), mdns_pool()   buffer pools
//   name()        the composition's name, hostname()   the mDNS host label
//   rng()         a random::generator keyed from the platform entropy source
//   optional: configure_network(stop) -> task<void>
//   optional: unix_time() -> std::int64_t, a wall clock (then responses carry Date)
#pragma once

#include <vtr/coro/when_all.hpp>
#include <vtr/http/server.hpp>
#include <vtr/mdns/responder.hpp>

namespace web_app {

using namespace vtr;

template <class Timers, class Env>
struct greeting {
  Timers* timers;
  time::instant started;
  const char* composition;
  const char* const* hostname; // the responder's current label (it may be renamed)
  std::uint64_t served = 0;
  Env* env = nullptr;

  // Only where the composition has a wall clock; the server then sends Date.
  std::int64_t unix_time() const noexcept
    requires requires(Env& e) { e.unix_time(); }
  {
    return env->unix_time();
  }

  void operator()(const http::request& rq, http::response& rs) {
    ++served;
    if (rq.path() != "/") {
      rs.status = 404;
      rs.write("not found\n");
      return;
    }
    const time::duration up = timers->now() - started;
    const std::uint64_t ms = static_cast<std::uint64_t>(up.ns / 1'000'000);
    rs.write("Hello from vtr!\nhost: ");
    rs.write(*hostname);
    rs.write(".local\ncomposition: ");
    rs.write(composition);
    rs.write("\nuptime_ms: ");
    rs.write_number(ms);
    rs.write("\nrequests: ");
    rs.write_number(served);
    rs.write("\n");
  }
};

template <class Env>
io::ipv4_address address_of(void* ctx) noexcept {
  return static_cast<Env*>(ctx)->address();
}

template <class Env>
struct app {
  using timers_type = std::remove_reference_t<decltype(std::declval<Env&>().timers())>;
  using socket_type = std::remove_reference_t<decltype(std::declval<Env&>().mdns_socket())>;

  explicit app(Env& e) noexcept
      : env(&e),
        responder(e.mdns_socket(), e.timers(), e.mdns_pool(), &address_of<Env>, &e, mdns_config(e)),
        handler{&e.timers(), e.timers().now(), e.name(), &label, 0, &e} {
    label = responder.hostname();
  }

  static mdns::config mdns_config(Env& e) noexcept {
    random::generator& g = e.rng();
    mdns::config c{.seed = random::key{g.next(), g.next()}};
    c.hostname = e.hostname();
    return c;
  }

  task<void> run(io::cancel_token stop) {
    if constexpr (requires { env->configure_network(stop); })
      co_await when_all(env->configure_network(stop), run_mdns(stop), run_http(stop));
    else
      co_await when_all(run_mdns(stop), run_http(stop));
  }

  task<void> run_mdns(io::cancel_token stop) { co_await responder.run(stop); }
  task<void> run_http(io::cancel_token stop) {
    co_await http::serve(env->http_listener(), env->timers(), env->spawner(), env->conn_pool(),
                         env->resp_pool(), handler, http_cfg, http_stats, 32, stop);
  }

  Env* env;
  mdns::responder<socket_type, timers_type> responder;
  const char* label = nullptr;
  greeting<timers_type, Env> handler;
  http::server_config http_cfg{};
  http::server_stats http_stats{};
};

} // namespace web_app
