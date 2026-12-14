// The simulated web host: `web::run<Api>(state...)` for a twin test, the application file
// built unchanged against the native stack of a simulated host
// (vtr/net/testing/sim_network.hpp). The test fills a sim_host::environment (the stack,
// the executor, the resolver's server and seed, the stop), points sim_host::current at it
// and calls vtr::platform::app_main(). There `run` builds the application and its server
// on the environment, spawns the accept loop on the executor and returns 0 at once; the
// test then drives the network and reads the counters the environment exposes. The
// environment owns what `run` built (the application, its pools and the fetcher's) and
// destroys it: the test runs the stop to its end, and destroys the environment after the
// simulated stacks, which may hold the pools' buffers until they are gone. Hosted only (the
// application is on the heap): a test's composition, not an image's. An application that
// also asks for HTTPS passes a `web::https` first, declared with that overload by
// <vtr/web/https.hpp> (decision 0103); its server's DRBG is seeded from the environment's
// seed, so a twin's handshakes are the same in every run.
#pragma once

#include <cstdint>
#include <vtr/core/panic.hpp>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web_host/application.hpp>

namespace vtr::platform {
// The application file's entry, which calls web::run (the image platforms declare it in
// vtr/platform/platform.hpp).
int app_main() noexcept;
} // namespace vtr::platform

namespace vtr::web_host {
struct https_stats;       // <vtr/web_host/https.hpp>
struct connection_budget; // likewise
} // namespace vtr::web_host

namespace vtr::web {

namespace sim_host {
using resolver_type = dns::resolver<net::legacy::udp_socket_source, exec::executor, 4>;
using connector_type =
    dns::connector<resolver_type, net::legacy::tcp_stream_source, exec::executor>;
} // namespace sim_host

// What an application's handler names to fetch from another web server (fetch.hpp).
using fetcher = basic_fetcher<sim_host::connector_type, exec::executor>;

namespace sim_host {

// What a twin test gives `run`, and what `run` gives back. Neither copied nor moved.
struct environment {
  net::stack* stack = nullptr;                // the simulated host's; outlives the environment
  exec::executor* ex = nullptr;               // the network's; likewise
  io::ipv4_address dns_server{};              // the resolver's server; unspecified: none
  random::key seed;                           // the resolver's and the TLS DRBG's
  std::uint16_t port = 80;                    // the HTTP listener's
  io::cancel_token stop;                      // ends the server and every request
  const http::server_stats* server = nullptr; // set by run
  const router_stats* router = nullptr;       // set by run
  const fetch_stats* fetches = nullptr;       // set by run when the table takes a fetcher
  // Set by run when the application asks for HTTPS: the TLS server's counters and budget.
  const web_host::https_stats* https = nullptr;
  const web_host::connection_budget* https_budget = nullptr;

  explicit environment(random::key resolver_seed) noexcept : seed(resolver_seed) {}
  environment(const environment&) = delete;
  environment& operator=(const environment&) = delete;
  ~environment() {
    if (destroy_ != nullptr)
      destroy_(app_);
  }
  // For run only: takes what it built, destroyed with the environment.
  void own(void* app, void (*destroy)(void*)) noexcept {
    VTR_ASSERT(app_ == nullptr);
    app_ = app;
    destroy_ = destroy;
  }

private:
  void* app_ = nullptr;
  void (*destroy_)(void*) = nullptr;
};

// The environment app_main's run uses: set by the test before it calls app_main.
inline environment* current = nullptr;

// The fetcher and what it stands on: the resolver over the host's UDP, the connector over
// its TCP, the client's own pool.
struct fetch_parts {
  explicit fetch_parts(environment& env)
      : sockets(net::udp_socket_source{env.stack}), streams(net::tcp_stream_source{env.stack}),
        resolver(sockets, *env.ex, resolver_pool, dns::config{.seed = env.seed}),
        connector(resolver, streams, *env.ex), fetch(connector, *env.ex, client_pool) {
    if (env.dns_server != io::ipv4_address{}) {
      const io::ipv4_endpoint server{env.dns_server, dns::server_port};
      resolver.set_servers(std::span(&server, 1));
    }
  }
  fixed_buffer_pool<2048, 8> resolver_pool;
  fixed_buffer_pool<8192, 16> client_pool; // two per get: request and response
  net::legacy::udp_socket_source sockets;
  net::legacy::tcp_stream_source streams;
  resolver_type resolver;
  connector_type connector;
  fetcher fetch;
};
// No fetcher: the table takes none.
struct no_fetch_parts {
  explicit no_fetch_parts(environment&) noexcept {}
};

// What `run` builds and the environment owns.
template <class Api, class... State>
struct bundle {
  using application_type = web_host::application<Api, fetcher, State...>;
  using parts_type = std::conditional_t<application_type::fetches, fetch_parts, no_fetch_parts>;

  template <class... Args>
  explicit bundle(environment& env, Args&&... args)
      : parts(env), app(pointer(parts), std::forward<Args>(args)...) {}

  static fetcher* pointer(parts_type& built) noexcept {
    if constexpr (application_type::fetches)
      return &built.fetch;
    else
      return nullptr;
  }

  fixed_buffer_pool<16384, 8> conn_pool;
  fixed_buffer_pool<4096, 8> resp_pool;
  parts_type parts;
  application_type app;
  http::server_config cfg = web_host::server_config();
  http::server_stats stats;
};

// The accept loop, owning its listener: the listener closes when the server stops.
template <class Router>
vtr::task<void> serve(net::legacy::tcp_listener listener, exec::executor& ex,
                      buffer_pool& conn_pool, buffer_pool& resp_pool, Router& router,
                      const http::server_config& cfg, http::server_stats& stats,
                      io::cancel_token stop) {
  co_await http::serve(listener, ex, ex, conn_pool, resp_pool, router, cfg, stats,
                       web_host::max_connections, stop);
}

} // namespace sim_host

struct https; // <vtr/web/https.hpp>

// Builds the application from `state` on sim_host::current and starts serving it (see
// the header comment): 0, or 1 when the port cannot be listened on.
template <class Api, class... State>
  requires(!(std::is_same_v<std::remove_cvref_t<State>, https> || ...))
int run(State&&... state) {
  sim_host::environment* env = sim_host::current;
  VTR_ASSERT(env != nullptr && env->stack != nullptr && env->ex != nullptr);
  using bundle_type = sim_host::bundle<Api, std::decay_t<State>...>;
  auto* built = new bundle_type(*env, std::forward<State>(state)...);
  env->own(built, [](void* p) { delete static_cast<bundle_type*>(p); });
  env->server = &built->stats;
  env->router = &built->app.stats();
  if constexpr (bundle_type::application_type::fetches)
    env->fetches = &built->parts.fetch.stats();
  auto listener = net::legacy::tcp_listen(*env->stack, env->port);
  if (!listener)
    return 1;
  env->ex->spawn(sim_host::serve(std::move(*listener), *env->ex, built->conn_pool, built->resp_pool,
                                 built->app.handler(), built->cfg, built->stats, env->stop));
  return 0;
}

} // namespace vtr::web
